#include "ata.h"
#include "vbe.h"
#include "tty.h"
#include "blackbox.h"
#include "string.h"

#define ATA_PRIMARY_IO      0x1F0u
#define ATA_PRIMARY_CTRL    0x3F6u
#define ATA_SECONDARY_IO    0x170u
#define ATA_SECONDARY_CTRL  0x376u

#define ATA_REG_DATA        0x00u
#define ATA_REG_SECCOUNT    0x02u
#define ATA_REG_LBA0        0x03u
#define ATA_REG_LBA1        0x04u
#define ATA_REG_LBA2        0x05u
#define ATA_REG_HDDEVSEL    0x06u
#define ATA_REG_COMMAND     0x07u
#define ATA_REG_STATUS      0x07u

#define ATA_CMD_READ_PIO        0x20u
#define ATA_CMD_WRITE_PIO       0x30u
#define ATA_CMD_CACHE_FLUSH     0xE7u
#define ATA_CMD_IDENTIFY_PACKET 0xA1u
#define ATA_CMD_IDENTIFY        0xECu

#define ATA_SR_BSY          0x80u
#define ATA_SR_DF           0x20u
#define ATA_SR_DRQ          0x08u
#define ATA_SR_ERR          0x01u

#define ATA_POLL_LIMIT      250000u

static ata_device_t devices[ATA_MAX_DRIVES];
static uint8_t g_active_drive = ATA_DRIVE_NONE;
static const char *g_last_error = NULL;
static uint32_t g_read_count = 0;
static uint32_t g_write_count = 0;

static uint16_t channel_io(uint8_t ch) {
    return (ch == 0u) ? ATA_PRIMARY_IO : ATA_SECONDARY_IO;
}

static uint16_t channel_ctrl(uint8_t ch) {
    return (ch == 0u) ? ATA_PRIMARY_CTRL : ATA_SECONDARY_CTRL;
}

const char *ata_drive_name(uint8_t drive) {
    switch (drive) {
        case ATA_DRIVE_PRIMARY_MASTER:   return "ATA0-Master";
        case ATA_DRIVE_PRIMARY_SLAVE:    return "ATA0-Slave";
        case ATA_DRIVE_SECONDARY_MASTER: return "ATA1-Master";
        case ATA_DRIVE_SECONDARY_SLAVE:  return "ATA1-Slave";
        default:                         return "None";
    }
}

const char *ata_drive_short_name(uint8_t drive) {
    switch (drive) {
        case ATA_DRIVE_PRIMARY_MASTER:   return "ata0m";
        case ATA_DRIVE_PRIMARY_SLAVE:    return "ata0s";
        case ATA_DRIVE_SECONDARY_MASTER: return "ata1m";
        case ATA_DRIVE_SECONDARY_SLAVE:  return "ata1s";
        default:                         return "none";
    }
}

uint8_t ata_active_drive(void) {
    return g_active_drive;
}

void ata_set_active_drive(uint8_t drive) {
    if (drive == ATA_DRIVE_NONE) {
        g_active_drive = ATA_DRIVE_NONE;
        return;
    }
    if (drive < ATA_MAX_DRIVES && devices[drive].present && devices[drive].writable) {
        g_active_drive = drive;
    }
}

bool ata_has_writable_disk(void) {
    return g_active_drive < ATA_MAX_DRIVES &&
           devices[g_active_drive].present &&
           devices[g_active_drive].writable;
}

const char *ata_last_error(void) {
    return g_last_error;
}

uint32_t ata_read_count(void) {
    return g_read_count;
}

uint32_t ata_write_count(void) {
    return g_write_count;
}

bool ata_is_sector_blank(const uint8_t *sector) {
    if (!sector) return false;
    for (uint32_t i = 0; i < ATA_SECTOR_SIZE; i++) {
        if (sector[i] != 0u) return false;
    }
    return true;
}

bool ata_has_boot_sig(const uint8_t *sector) {
    if (!sector) return false;
    return sector[510] == 0x55u && sector[511] == 0xAAu;
}

static void fmt_append_str(char *dst, size_t cap, size_t *pos, const char *s) {
    while (*s && *pos + 1u < cap) {
        dst[(*pos)++] = *s++;
    }
    dst[*pos] = '\0';
}

static void fmt_append_u64(char *dst, size_t cap, size_t *pos, uint64_t val) {
    char tmp[24];
    size_t n = 0;
    if (val == 0) {
        tmp[n++] = '0';
    } else {
        while (val > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (val % 10u));
            val /= 10u;
        }
    }
    while (n > 0 && *pos + 1u < cap) {
        dst[(*pos)++] = tmp[--n];
    }
    dst[*pos] = '\0';
}

void ata_format_size(uint64_t sectors, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    size_t pos = 0;
    if (sectors >= (1ull << 31)) {
        fmt_append_u64(dst, cap, &pos, sectors >> 31);
        fmt_append_str(dst, cap, &pos, " TB");
    } else if (sectors >= (1ull << 21)) {
        fmt_append_u64(dst, cap, &pos, sectors >> 21);
        fmt_append_str(dst, cap, &pos, " GB");
    } else if (sectors >= (1ull << 11)) {
        fmt_append_u64(dst, cap, &pos, sectors >> 11);
        fmt_append_str(dst, cap, &pos, " MB");
    } else {
        fmt_append_u64(dst, cap, &pos, sectors >> 1);
        fmt_append_str(dst, cap, &pos, " KB");
    }
}

static bool ata_fail(const char *reason) {
    g_last_error = reason;
    return false;
}

static void ata_400ns_delay(uint16_t ctrl) {
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
    (void)inb(ctrl);
}

static bool ata_wait_not_busy(uint16_t io, uint16_t ctrl) {
    (void)ctrl;
    uint32_t timeout = ATA_POLL_LIMIT;
    while (timeout--) {
        uint8_t status = inb(io + ATA_REG_STATUS);
        if (status == 0xFFu) return ata_fail("ATA bus floated high (0xFF); controller or drive disappeared.");
        if (!(status & ATA_SR_BSY)) return true;
    }
    return ata_fail("ATA controller stayed busy (BSY timeout).");
}

static bool ata_wait_drq(uint16_t io) {
    uint32_t timeout = ATA_POLL_LIMIT;
    while (timeout--) {
        uint8_t status = inb(io + ATA_REG_STATUS);
        if (status == 0xFFu) return ata_fail("ATA bus floated high (0xFF) waiting for DRQ.");
        if (status & ATA_SR_DF)  return ata_fail("ATA drive reported a device fault (SR_DF).");
        if (status & ATA_SR_ERR) return ata_fail("ATA drive reported an error bit (SR_ERR).");
        if (!(status & ATA_SR_BSY) && (status & ATA_SR_DRQ)) return true;
    }
    return ata_fail("ATA drive never became ready for transfer (DRQ timeout).");
}

static void ata_extract_model(const uint16_t *id_buf, char *out, size_t cap) {
    if (!out || cap < 41) return;
    for (int i = 0; i < 20; i++) {
        uint16_t w = id_buf[27 + i];
        char hi = (char)(w >> 8);
        char lo = (char)(w & 0xFFu);
        out[i * 2]     = (hi >= 32 && hi <= 126) ? hi : ' ';
        out[i * 2 + 1] = (lo >= 32 && lo <= 126) ? lo : ' ';
    }
    out[40] = '\0';
    for (int i = 39; i >= 0 && out[i] == ' '; i--) {
        out[i] = '\0';
    }
    if (out[0] == '\0') {
        const char *fallback = "Generic IDE Drive";
        size_t i = 0;
        while (fallback[i] && i + 1 < cap) {
            out[i] = fallback[i];
            i++;
        }
        out[i] = '\0';
    }
}

static bool ata_validate(uint8_t drive, uint32_t lba, uint8_t count, const void *buffer) {
    if (drive >= ATA_MAX_DRIVES) {
        return ata_fail("Invalid ATA drive slot (valid: 0..3).");
    }
    if (!devices[drive].present) {
        return ata_fail("Selected ATA drive slot is empty.");
    }
    if (devices[drive].type != ATA_DEV_ATA || !devices[drive].writable) {
        return ata_fail("Selected drive is not a writable ATA disk (ATAPI/CD-ROM or zero-size device).");
    }
    if (count == 0 || !buffer) {
        return ata_fail("Invalid ATA transfer request (zero count or NULL buffer).");
    }
    if (lba >= devices[drive].sectors || count > devices[drive].sectors - lba) {
        return ata_fail("Requested LBA range exceeds addressable 28-bit disk bounds.");
    }
    return true;
}

static void ata_identify_slot(uint8_t slot, uint8_t ch, uint8_t bus_drv) {
    ata_device_t *dev = &devices[slot];
    memset(dev, 0, sizeof(*dev));
    dev->channel = ch;
    dev->drive_on_bus = bus_drv;

    uint16_t io = channel_io(ch);
    uint16_t ctrl = channel_ctrl(ch);

    outb(io + ATA_REG_HDDEVSEL, (uint8_t)(0xA0u | (bus_drv << 4)));
    ata_400ns_delay(ctrl);

    uint8_t pre_status = inb(io + ATA_REG_STATUS);
    if (pre_status == 0xFFu) return;

    outb(io + ATA_REG_SECCOUNT, 0);
    outb(io + ATA_REG_LBA0, 0);
    outb(io + ATA_REG_LBA1, 0);
    outb(io + ATA_REG_LBA2, 0);
    outb(io + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    ata_400ns_delay(ctrl);

    uint8_t status = inb(io + ATA_REG_STATUS);
    if (status == 0x00u || status == 0xFFu) return;

    if (!ata_wait_not_busy(io, ctrl)) return;

    uint8_t lba1 = inb(io + ATA_REG_LBA1);
    uint8_t lba2 = inb(io + ATA_REG_LBA2);

    if ((lba1 == 0x14u && lba2 == 0xEBu) || (lba1 == 0x69u && lba2 == 0x96u)) {
        dev->present = true;
        dev->writable = false;
        dev->type = ATA_DEV_ATAPI;
        const char *label = "ATAPI CD/DVD-ROM";
        memcpy(dev->model, label, strlen(label) + 1u);

        outb(io + ATA_REG_COMMAND, ATA_CMD_IDENTIFY_PACKET);
        ata_400ns_delay(ctrl);
        if (ata_wait_drq(io)) {
            uint16_t pkt[256];
            for (int i = 0; i < 256; i++) pkt[i] = inw(io + ATA_REG_DATA);
            ata_extract_model(pkt, dev->model, sizeof(dev->model));
        }
        return;
    }

    if (lba1 != 0x00u || lba2 != 0x00u) return;
    if (!ata_wait_drq(io)) return;

    uint16_t id_buf[256];
    for (int i = 0; i < 256; i++) {
        id_buf[i] = inw(io + ATA_REG_DATA);
    }

    if (id_buf[0] & 0x8000u) {
        dev->present = true;
        dev->writable = false;
        dev->type = ATA_DEV_ATAPI;
        ata_extract_model(id_buf, dev->model, sizeof(dev->model));
        return;
    }

    uint64_t lba28 = ((uint64_t)id_buf[61] << 16) | (uint64_t)id_buf[60];
    bool has_lba48 = (id_buf[83] & (1u << 10)) != 0u;
    uint64_t lba48 = 0;
    if (has_lba48) {
        lba48 = ((uint64_t)id_buf[103] << 48) |
                ((uint64_t)id_buf[102] << 32) |
                ((uint64_t)id_buf[101] << 16) |
                (uint64_t)id_buf[100];
    }

    uint64_t total = (has_lba48 && lba48 > lba28) ? lba48 : lba28;
    uint32_t pio_sectors = (total > ATA_MAX_PIO28_SECTORS) ? ATA_MAX_PIO28_SECTORS : (uint32_t)total;

    dev->present = true;
    dev->type = ATA_DEV_ATA;
    dev->lba48_supported = has_lba48;
    dev->total_sectors = total;
    dev->sectors = pio_sectors;
    dev->writable = (pio_sectors > 0u);
    ata_extract_model(id_buf, dev->model, sizeof(dev->model));
}

void ata_init(void) {
    g_last_error = NULL;
    g_active_drive = ATA_DRIVE_NONE;
    g_read_count = 0;
    g_write_count = 0;

    for (uint8_t d = 0; d < ATA_MAX_DRIVES; d++) {
        memset(&devices[d], 0, sizeof(devices[d]));
    }

    for (uint8_t ch = 0; ch < 2u; ch++) {
        uint16_t io = channel_io(ch);
        uint16_t ctrl = channel_ctrl(ch);
        if (inb(io + ATA_REG_STATUS) == 0xFFu) {
            continue;
        }
        outb(ctrl, 0x02u);
        ata_identify_slot((uint8_t)(ch * 2u), ch, 0u);
        ata_identify_slot((uint8_t)(ch * 2u + 1u), ch, 1u);
    }

    g_last_error = NULL;

    for (uint8_t d = 0; d < ATA_MAX_DRIVES; d++) {
        if (devices[d].present && devices[d].writable && g_active_drive == ATA_DRIVE_NONE) {
            g_active_drive = d;
        }
    }

    char size_buf[24];
    uint8_t found = 0;
    for (uint8_t d = 0; d < ATA_MAX_DRIVES; d++) {
        if (!devices[d].present) continue;
        found++;
        vp_write(VP_TRACE, "  ", COLOR_WHITE);
        vp_write(VP_TRACE, ata_drive_name(d), COLOR_WHITE);
        vp_write(VP_TRACE, ": ", COLOR_WHITE);
        vp_write(VP_TRACE, devices[d].model, COLOR_LIGHT_GRAY);
        if (devices[d].type == ATA_DEV_ATAPI) {
            vp_write(VP_TRACE, " [ATAPI read-only]\n", COLOR_GRAY);
        } else {
            ata_format_size(devices[d].total_sectors, size_buf, sizeof(size_buf));
            vp_write(VP_TRACE, " (", COLOR_WHITE);
            vp_write(VP_TRACE, size_buf, COLOR_WHITE);
            if (devices[d].total_sectors > ATA_MAX_PIO28_SECTORS) {
                vp_write(VP_TRACE, ", capped 128 GB PIO28", COLOR_GRAY);
            }
            vp_write(VP_TRACE, ")\n", COLOR_WHITE);
        }
    }
    if (found == 0) {
        vp_write(VP_TRACE, "  No legacy IDE/ATA drives detected (continuing in live mode).\n", COLOR_GRAY);
    }
}

ata_device_t *ata_get_device(uint8_t drive) {
    if (drive >= ATA_MAX_DRIVES) return NULL;
    return &devices[drive];
}

bool ata_read_sectors(uint8_t drive, uint32_t lba, uint8_t count, void *buffer) {
    if (!ata_validate(drive, lba, count, buffer)) return false;
    g_last_error = NULL;

    uint16_t io = channel_io(devices[drive].channel);
    uint16_t ctrl = channel_ctrl(devices[drive].channel);
    uint8_t bus_drv = devices[drive].drive_on_bus;

    if (!ata_wait_not_busy(io, ctrl)) return false;

    outb(io + ATA_REG_HDDEVSEL, (uint8_t)(0xE0u | (bus_drv << 4) | ((lba >> 24) & 0x0Fu)));
    ata_400ns_delay(ctrl);

    outb(io + ATA_REG_SECCOUNT, count);
    outb(io + ATA_REG_LBA0, (uint8_t)(lba & 0xFFu));
    outb(io + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFFu));
    outb(io + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFFu));
    outb(io + ATA_REG_COMMAND, ATA_CMD_READ_PIO);

    uint8_t *dst = (uint8_t *)buffer;
    for (uint8_t s = 0; s < count; s++) {
        ata_400ns_delay(ctrl);
        if (!ata_wait_drq(io)) return false;
        for (int i = 0; i < 256; i++) {
            uint16_t w = inw(io + ATA_REG_DATA);
            *dst++ = (uint8_t)(w & 0xFFu);
            *dst++ = (uint8_t)(w >> 8);
        }
    }
    g_read_count++;
    blackbox_log(BB_EV_ATA_READ, (uint16_t)drive, lba, count, 0);
    return true;
}

bool ata_write_sectors(uint8_t drive, uint32_t lba, uint8_t count, const void *buffer) {
    if (!ata_validate(drive, lba, count, buffer)) return false;
    g_last_error = NULL;

    uint16_t io = channel_io(devices[drive].channel);
    uint16_t ctrl = channel_ctrl(devices[drive].channel);
    uint8_t bus_drv = devices[drive].drive_on_bus;

    if (!ata_wait_not_busy(io, ctrl)) return false;

    outb(io + ATA_REG_HDDEVSEL, (uint8_t)(0xE0u | (bus_drv << 4) | ((lba >> 24) & 0x0Fu)));
    ata_400ns_delay(ctrl);

    outb(io + ATA_REG_SECCOUNT, count);
    outb(io + ATA_REG_LBA0, (uint8_t)(lba & 0xFFu));
    outb(io + ATA_REG_LBA1, (uint8_t)((lba >> 8) & 0xFFu));
    outb(io + ATA_REG_LBA2, (uint8_t)((lba >> 16) & 0xFFu));
    outb(io + ATA_REG_COMMAND, ATA_CMD_WRITE_PIO);

    const uint8_t *src = (const uint8_t *)buffer;
    for (uint8_t s = 0; s < count; s++) {
        ata_400ns_delay(ctrl);
        if (!ata_wait_drq(io)) return false;
        for (int i = 0; i < 256; i++) {
            uint16_t w = (uint16_t)src[0] | ((uint16_t)src[1] << 8);
            outw(io + ATA_REG_DATA, w);
            src += 2;
        }
    }

    outb(io + ATA_REG_COMMAND, ATA_CMD_CACHE_FLUSH);
    if (!ata_wait_not_busy(io, ctrl)) return false;
    uint8_t end_status = inb(io + ATA_REG_STATUS);
    if (end_status & (ATA_SR_ERR | ATA_SR_DF)) {
        return ata_fail("ATA cache flush reported an error.");
    }
    g_write_count++;
    blackbox_log(BB_EV_ATA_WRITE, (uint16_t)drive, lba, count, 0);
    return true;
}
