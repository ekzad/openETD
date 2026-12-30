#ifndef MAVISYS_MAVIFS_H
#define MAVISYS_MAVIFS_H

#include "types.h"

/* MaviFS: Simple flat filesystem on 10MB Primary Slave Disk (20480 sectors)
 * Sector 0      : Superblock (magic "MAVIFS01", total_sectors, file_count)
 * Sectors 1..8  : File Allocation Table (64 file entries * 64 bytes = 4096 bytes)
 * Sectors 9..20479: Data Blocks
 */
#define MAVIFS_MAGIC      0x3146564D /* "MVF1" */
#define MAVIFS_MAX_FILES  64
#define MAVIFS_NAME_LEN   32

typedef struct {
    char name[MAVIFS_NAME_LEN];
    uint32_t start_lba;
    uint32_t size_bytes;
    uint8_t  used;
    uint8_t  reserved[23];
} __attribute__((packed)) mavifs_entry_t;

typedef struct {
    uint32_t magic;
    uint32_t total_sectors;
    uint32_t file_count;
    uint8_t  reserved[500];
} __attribute__((packed)) mavifs_superblock_t;

void mavifs_init(void);
bool mavifs_format(void);
bool mavifs_write_file(const char* name, const uint8_t* data, uint32_t size);
int32_t mavifs_read_file(const char* name, uint8_t* buffer, uint32_t max_size);
void mavifs_list_files(void);

#endif
