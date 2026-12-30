#ifndef OPENETD_ATA_H
#define OPENETD_ATA_H

#include "types.h"

#define ATA_DRIVE_MASTER           0u
#define ATA_DRIVE_SLAVE            1u
#define ATA_DRIVE_PRIMARY_MASTER   0u
#define ATA_DRIVE_PRIMARY_SLAVE    1u
#define ATA_DRIVE_SECONDARY_MASTER 2u
#define ATA_DRIVE_SECONDARY_SLAVE  3u
#define ATA_MAX_DRIVES             4u
#define ATA_DRIVE_NONE             0xFFu

#define ATA_SECTOR_SIZE            512u
#define ATA_MAX_PIO28_SECTORS      0x0FFFFFFFu

typedef enum {
    ATA_DEV_NONE = 0,
    ATA_DEV_ATA = 1,
    ATA_DEV_ATAPI = 2
} ata_dev_type_t;

typedef struct {
    bool           present;
    bool           writable;
    bool           lba48_supported;
    ata_dev_type_t type;
    uint8_t        channel;
    uint8_t        drive_on_bus;
    uint32_t       sectors;
    uint64_t       total_sectors;
    char           model[41];
} ata_device_t;

void ata_init(void);
ata_device_t *ata_get_device(uint8_t drive);
const char *ata_drive_name(uint8_t drive);
const char *ata_drive_short_name(uint8_t drive);
uint8_t ata_active_drive(void);
void ata_set_active_drive(uint8_t drive);
bool ata_has_writable_disk(void);
void ata_format_size(uint64_t sectors, char *dst, size_t cap);
bool ata_is_sector_blank(const uint8_t *sector);
bool ata_has_boot_sig(const uint8_t *sector);
const char *ata_last_error(void);
uint32_t ata_read_count(void);
uint32_t ata_write_count(void);
bool ata_read_sectors(uint8_t drive, uint32_t lba, uint8_t count, void *buffer);
bool ata_write_sectors(uint8_t drive, uint32_t lba, uint8_t count, const void *buffer);

#endif
