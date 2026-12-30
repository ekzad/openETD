#include "mavifs.h"
#include "ata.h"
#include "vbe.h"
#include "string.h"

static mavifs_superblock_t sb;
static mavifs_entry_t file_table[MAVIFS_MAX_FILES];
static bool fs_mounted = false;

static bool sync_metadata(void) {
    if (!ata_write_sectors(ATA_DRIVE_SLAVE, 0, 1, &sb)) return false;
    if (!ata_write_sectors(ATA_DRIVE_SLAVE, 1, 8, file_table)) return false;
    return true;
}

bool mavifs_format(void) {
    ata_device_t* dev = ata_get_device(ATA_DRIVE_SLAVE);
    if (!dev || !dev->present) {
        console_print_color("  [ERROR] No 10MB storage disk attached on Primary Slave!\n", COLOR_RED);
        return false;
    }

    memset(&sb, 0, sizeof(sb));
    sb.magic = MAVIFS_MAGIC;
    sb.total_sectors = dev->sectors;
    sb.file_count = 0;

    memset(file_table, 0, sizeof(file_table));

    if (!sync_metadata()) {
        console_print_color("  [ERROR] Failed to write MaviFS superblock!\n", COLOR_RED);
        return false;
    }

    fs_mounted = true;
    return true;
}

void mavifs_init(void) {
    ata_device_t* dev = ata_get_device(ATA_DRIVE_SLAVE);
    if (!dev || !dev->present) {
        console_print_color("  [ERROR] Storage disk (disk.img) not detected on ATA0-Slave!\n", COLOR_RED);
        return;
    }

    if (!ata_read_sectors(ATA_DRIVE_SLAVE, 0, 1, &sb)) {
        console_print_color("  [ERROR] Unable to read superblock from disk.img!\n", COLOR_RED);
        return;
    }

    if (sb.magic != MAVIFS_MAGIC) {
        console_print("  Unformatted 10MB disk detected. Initializing empty MaviFS... ");
        if (mavifs_format()) {
            console_print_color("OK\n", COLOR_LIGHT_GRAY);
        }
    } else {
        ata_read_sectors(ATA_DRIVE_SLAVE, 1, 8, file_table);
        fs_mounted = true;
        console_print("  MaviFS mounted (");
        console_print_dec(sb.file_count);
        console_print(" files stored, ");
        console_print_dec((sb.total_sectors * 512) / (1024 * 1024));
        console_print(" MB capacity)\n");
    }
}

bool mavifs_write_file(const char* name, const uint8_t* data, uint32_t size) {
    if (!fs_mounted) return false;

    /* Find free slot or existing file with same name */
    int slot = -1;
    uint32_t next_free_lba = 9;

    for (int i = 0; i < MAVIFS_MAX_FILES; i++) {
        if (file_table[i].used) {
            uint32_t secs = (file_table[i].size_bytes + 511) / 512;
            if (secs == 0) secs = 1;
            uint32_t end_lba = file_table[i].start_lba + secs;
            if (end_lba > next_free_lba) next_free_lba = end_lba;

            if (strcmp(file_table[i].name, name) == 0) {
                slot = i;
            }
        } else if (slot == -1) {
            slot = i;
        }
    }

    if (slot == -1) return false;

    uint32_t sectors_needed = (size + 511) / 512;
    if (sectors_needed == 0) sectors_needed = 1;
    if (next_free_lba + sectors_needed >= sb.total_sectors) return false;

    /* Pad write buffer to sector boundary */
    uint8_t sector_buf[512];
    for (uint32_t s = 0; s < sectors_needed; s++) {
        memset(sector_buf, 0, 512);
        uint32_t offset = s * 512;
        uint32_t chunk = (size > offset) ? (size - offset) : 0;
        if (chunk > 512) chunk = 512;
        if (chunk > 0) memcpy(sector_buf, data + offset, chunk);

        if (!ata_write_sectors(ATA_DRIVE_SLAVE, next_free_lba + s, 1, sector_buf)) {
            return false;
        }
    }

    if (!file_table[slot].used) {
        sb.file_count++;
    }

    memset(&file_table[slot], 0, sizeof(mavifs_entry_t));
    for (int i = 0; i < MAVIFS_NAME_LEN - 1 && name[i]; i++) {
        file_table[slot].name[i] = name[i];
    }
    file_table[slot].start_lba = next_free_lba;
    file_table[slot].size_bytes = size;
    file_table[slot].used = 1;

    return sync_metadata();
}

int32_t mavifs_read_file(const char* name, uint8_t* buffer, uint32_t max_size) {
    if (!fs_mounted) return -1;

    for (int i = 0; i < MAVIFS_MAX_FILES; i++) {
        if (file_table[i].used && strcmp(file_table[i].name, name) == 0) {
            uint32_t to_read = file_table[i].size_bytes;
            if (to_read > max_size) to_read = max_size;

            uint32_t sectors = (to_read + 511) / 512;
            uint8_t sector_buf[512];
            uint32_t copied = 0;

            for (uint32_t s = 0; s < sectors; s++) {
                if (!ata_read_sectors(ATA_DRIVE_SLAVE, file_table[i].start_lba + s, 1, sector_buf)) {
                    return -1;
                }
                uint32_t chunk = to_read - copied;
                if (chunk > 512) chunk = 512;
                memcpy(buffer + copied, sector_buf, chunk);
                copied += chunk;
            }
            return (int32_t)copied;
        }
    }
    return -1;
}

void mavifs_list_files(void) {
    if (!fs_mounted) {
        console_print_color("Error: MaviFS is not mounted.\n", COLOR_RED);
        return;
    }

    console_print_color("Files on disk.img (MaviFS):\n", COLOR_LIGHT_GRAY);
    if (sb.file_count == 0) {
        console_print_color("  (empty)\n", COLOR_GRAY);
        return;
    }

    for (int i = 0; i < MAVIFS_MAX_FILES; i++) {
        if (file_table[i].used) {
            console_print("  ");
            console_print(file_table[i].name);
            console_print("  (");
            console_print_dec(file_table[i].size_bytes);
            console_print(" bytes, LBA ");
            console_print_dec(file_table[i].start_lba);
            console_print(")\n");
        }
    }
}
