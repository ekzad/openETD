#include "commands.h"
#include "vbe.h"
#include "tty.h"
#include "ata.h"
#include "etdfs.h"
#include "idt.h"
#include "blackbox.h"
#include "string.h"

static bool parse_uint_safe(const char *s, uint32_t *out) {
    if (!s || !out || *s < '0' || *s > '9') return false;
    uint32_t val = 0;
    while (*s >= '0' && *s <= '9') {
        uint32_t digit = (uint32_t)(*s - '0');
        if (val > (UINT32_MAX - digit) / 10u) return false;
        val = val * 10u + digit;
        s++;
    }
    while (*s == ' ') s++;
    if (*s != '\0') return false;
    *out = val;
    return true;
}

void cmd_kernelpanic(const char *arg) {
    if (!arg || arg[0] == '\0') {
        kernel_panic("On-command panic trigger (trigopan)", NULL);
        return;
    }
    while (*arg == ' ') arg++;
    if (strcmp(arg, "pf") == 0) {
        registers_t fake;
        memset(&fake, 0, sizeof(fake));
        fake.int_no = 14;
        fake.err_code = 0x02;
        fake.cs = 0x08;
        fake.rip = (uint64_t)(uintptr_t)cmd_disktest + 0x24u;
        fake.rsp = 0xFFFFFFFF80028000ull;
        kernel_panic_fault("Simulated Page Fault (trigopan pf)", &fake, 0x18ull);
        return;
    }
    if (strcmp(arg, "gp") == 0) {
        registers_t fake;
        memset(&fake, 0, sizeof(fake));
        fake.int_no = 13;
        fake.err_code = 0x32;
        fake.cs = 0x08;
        fake.rip = (uint64_t)(uintptr_t)vbe_fill_rect + 0x10u;
        fake.rsp = 0xFFFFFFFF80028000ull;
        kernel_panic_fault("Simulated General Protection Fault (trigopan gp)", &fake, 0ull);
        return;
    }
    kernel_panic(arg, NULL);
}

void cmd_disks(void) {
    uint8_t active = ata_active_drive();
    uint8_t fs_drv = etdfs_drive();
    uint8_t found = 0;
    char size_buf[24];

    vp_write(VP_SHELL, "Detected IDE/ATA devices:\n", COLOR_LIGHT_GRAY);
    for (uint8_t d = 0; d < ATA_MAX_DRIVES; d++) {
        ata_device_t *dev = ata_get_device(d);
        if (!dev || !dev->present) continue;
        found++;

        vp_write(VP_SHELL, (d == active) ? "  * " : "    ", COLOR_WHITE);
        vp_write(VP_SHELL, ata_drive_name(d), COLOR_WHITE);
        vp_write(VP_SHELL, ": ", COLOR_GRAY);
        vp_write(VP_SHELL, dev->model, COLOR_LIGHT_GRAY);

        if (dev->type == ATA_DEV_ATAPI) {
            vp_write(VP_SHELL, "  [ATAPI read-only]\n", COLOR_GRAY);
        } else {
            ata_format_size(dev->total_sectors, size_buf, sizeof(size_buf));
            vp_write(VP_SHELL, "  (", COLOR_WHITE);
            vp_write(VP_SHELL, size_buf, COLOR_WHITE);
            if (d == fs_drv && etdfs_is_mounted()) {
                vp_write(VP_SHELL, ", openETDFS mounted", COLOR_LIGHT_GRAY);
            } else if (d == active && etdfs_state() == ETDFS_STATE_FOREIGN_UNTOUCHED) {
                vp_write(VP_SHELL, ", foreign data - read-only safe", COLOR_GRAY);
            }
            vp_write(VP_SHELL, ")\n", COLOR_WHITE);
        }
    }

    if (found == 0) {
        vp_write(VP_SHELL, "  (none - running in live mode)\n", COLOR_GRAY);
    }
}

void cmd_reboot(void) {
    blackbox_log(BB_EV_REBOOT, 0, 0, 0, 0);
    __asm__ volatile ("cli");
    for (uint32_t i = 0; i < 65536u; i++) {
        uint8_t status = inb(0x64);
        if (status == 0xFFu) break;
        if (!(status & 0x02u)) {
            outb(0x64, 0xFE);
            break;
        }
    }
    vp_write(VP_SHELL, "\nHardware reset not signaled by PS/2 controller. Safe to power-cycle or reset VM.\n", COLOR_LIGHT_GRAY);
    for (;;) __asm__ volatile ("hlt");
}

void cmd_disktest(void) {
    uint8_t drive = ata_active_drive();
    ata_device_t *dev = ata_get_device(drive);
    if (!dev || !dev->present || !dev->writable || dev->sectors == 0) {
        vp_write(VP_SHELL, "Info: No writable IDE/ATA disk attached (live mode). Attach a blank disk to run disktest.\n", COLOR_LIGHT_GRAY);
        return;
    }

    if (!etdfs_is_mounted() || etdfs_drive() != drive) {
        vp_write(VP_SHELL, "Safety stop: ", COLOR_RED);
        vp_write(VP_SHELL, ata_drive_name(drive), COLOR_RED);
        vp_write(VP_SHELL, " does not have a mounted openETDFS volume.\n", COLOR_RED);
        vp_write(VP_SHELL, "Write test skipped so existing disk data cannot be overwritten. Use 'diskread 0' to inspect safely.\n", COLOR_LIGHT_GRAY);
        return;
    }

    vp_write(VP_SHELL, "Running ATA PIO R/W test on ", COLOR_WHITE);
    vp_write(VP_SHELL, ata_drive_name(drive), COLOR_LIGHT_GRAY);
    vp_write(VP_SHELL, "...\n", COLOR_WHITE);

    uint32_t test_lba = dev->sectors - 1u;
    uint8_t write_buf[ATA_SECTOR_SIZE];
    uint8_t read_buf[ATA_SECTOR_SIZE];

    for (uint32_t i = 0; i < ATA_SECTOR_SIZE; i++) {
        write_buf[i] = (uint8_t)((i * 7u + 0x5Au) & 0xFFu);
        read_buf[i] = 0;
    }

    if (!ata_write_sectors(drive, test_lba, 1, write_buf)) {
        const char *reason = ata_last_error();
        vp_write(VP_SHELL, "Error: ATA write failed: ", COLOR_RED);
        vp_write(VP_SHELL, reason ? reason : "unknown error", COLOR_RED);
        vp_write(VP_SHELL, "\n", COLOR_RED);
        return;
    }

    if (!ata_read_sectors(drive, test_lba, 1, read_buf)) {
        const char *reason = ata_last_error();
        vp_write(VP_SHELL, "Error: ATA read failed: ", COLOR_RED);
        vp_write(VP_SHELL, reason ? reason : "unknown error", COLOR_RED);
        vp_write(VP_SHELL, "\n", COLOR_RED);
        return;
    }

    for (uint32_t i = 0; i < ATA_SECTOR_SIZE; i++) {
        if (write_buf[i] != read_buf[i]) {
            vp_write(VP_SHELL, "Error: Verification mismatch at byte ", COLOR_RED);
            vp_print_dec(VP_SHELL, i, COLOR_RED);
            vp_write(VP_SHELL, ".\n", COLOR_RED);
            return;
        }
    }

    memset(write_buf, 0, sizeof(write_buf));
    if (!ata_write_sectors(drive, test_lba, 1, write_buf)) {
        const char *reason = ata_last_error();
        vp_write(VP_SHELL, "Warning: Cleanup zero-write failed: ", COLOR_RED);
        vp_write(VP_SHELL, reason ? reason : "unknown error", COLOR_RED);
        vp_write(VP_SHELL, "\n", COLOR_RED);
        return;
    }

    vp_write(VP_SHELL, "Success: 512-byte sector write, read, and verify passed on ", COLOR_LIGHT_GRAY);
    vp_write(VP_SHELL, ata_drive_name(drive), COLOR_WHITE);
    vp_write(VP_SHELL, " LBA ", COLOR_LIGHT_GRAY);
    vp_print_dec(VP_SHELL, test_lba, COLOR_WHITE);
    vp_write(VP_SHELL, "\n", COLOR_WHITE);
}

void cmd_diskread(const char *arg) {
    if (!arg) arg = "0";
    while (*arg == ' ') arg++;

    uint32_t lba = 0;
    if (*arg != '\0' && !parse_uint_safe(arg, &lba)) {
        vp_write(VP_SHELL, "Error: Invalid LBA '", COLOR_RED);
        vp_write(VP_SHELL, arg, COLOR_RED);
        vp_write(VP_SHELL, "'. Provide a non-negative integer (example: diskread 0).\n", COLOR_RED);
        return;
    }

    uint8_t drive = ata_active_drive();
    ata_device_t *dev = ata_get_device(drive);
    if (!dev || !dev->present || !dev->writable) {
        vp_write(VP_SHELL, "Info: No readable ATA disk detected (running in live mode).\n", COLOR_LIGHT_GRAY);
        return;
    }
    if (lba >= dev->sectors) {
        vp_write(VP_SHELL, "Error: LBA out of range (valid: 0..", COLOR_RED);
        vp_print_dec(VP_SHELL, dev->sectors > 0 ? dev->sectors - 1u : 0u, COLOR_RED);
        vp_write(VP_SHELL, ").\n", COLOR_RED);
        return;
    }

    uint8_t buf[ATA_SECTOR_SIZE];
    if (!ata_read_sectors(drive, lba, 1, buf)) {
        const char *reason = ata_last_error();
        vp_write(VP_SHELL, "Error: Failed to read LBA ", COLOR_RED);
        vp_print_dec(VP_SHELL, lba, COLOR_RED);
        vp_write(VP_SHELL, ": ", COLOR_RED);
        vp_write(VP_SHELL, reason ? reason : "unknown error", COLOR_RED);
        vp_write(VP_SHELL, "\n", COLOR_RED);
        return;
    }

    vp_write(VP_SHELL, ata_drive_name(drive), COLOR_WHITE);
    vp_write(VP_SHELL, " LBA ", COLOR_WHITE);
    vp_print_dec(VP_SHELL, lba, COLOR_WHITE);
    if (lba == 0 && ata_has_boot_sig(buf)) {
        vp_write(VP_SHELL, " [MBR/boot sig 0x55AA]", COLOR_LIGHT_GRAY);
    } else if (lba == 0 && buf[0] == 'E' && buf[1] == 'T' && buf[2] == 'D' && buf[3] == 'F') {
        vp_write(VP_SHELL, " [openETDFS superblock]", COLOR_LIGHT_GRAY);
    }
    vp_write(VP_SHELL, " (first 128 bytes):\n", COLOR_WHITE);

    static const char hex[] = "0123456789ABCDEF";
    for (int row = 0; row < 8; row++) {
        char line[80];
        size_t pos = 0;
        for (int col = 0; col < 16; col++) {
            uint8_t b = buf[row * 16 + col];
            line[pos++] = hex[(b >> 4) & 0xFu];
            line[pos++] = hex[b & 0xFu];
            line[pos++] = ' ';
        }
        line[pos++] = ' ';
        line[pos++] = '|';
        for (int col = 0; col < 16; col++) {
            uint8_t b = buf[row * 16 + col];
            line[pos++] = (b >= 32 && b <= 126) ? (char)b : '.';
        }
        line[pos++] = '|';
        line[pos++] = '\n';
        line[pos] = '\0';
        vp_write(VP_SHELL, "  ", COLOR_GRAY);
        vp_write(VP_SHELL, line, COLOR_WHITE);
    }
}
