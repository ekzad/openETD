#ifndef OPENETD_ETDFS_H
#define OPENETD_ETDFS_H

#include "types.h"

#define ETDFS_MAGIC         0x46445445u
#define ETDFS_VERSION       2u
#define ETDFS_MAX_FILES     64
#define ETDFS_NAME_LEN      32
#define ETDFS_TABLE_SECTORS 8u
#define ETDFS_DATA_START    (ETDFS_TABLE_SECTORS + 1u)
#define ETDFS_MIN_SECTORS   (ETDFS_DATA_START + 1u)

#define ETDFS_ROOT_IDX      0xFFFFu
#define ETDFS_KIND_FILE     1u
#define ETDFS_KIND_DIR      2u

typedef enum {
    ETDFS_STATE_NONE = 0,
    ETDFS_STATE_MOUNTED = 1,
    ETDFS_STATE_FOREIGN_UNTOUCHED = 2,
    ETDFS_STATE_TOO_SMALL = 3,
    ETDFS_STATE_CORRUPT = 4
} etdfs_disk_state_t;

typedef struct {
    char     name[ETDFS_NAME_LEN];
    uint32_t start_lba;
    uint32_t size_bytes;
    uint8_t  used;
    uint8_t  kind;
    uint16_t parent_idx;
    uint8_t  reserved[20];
} __attribute__((packed)) etdfs_entry_t;

#define ETDFS_PANIC_MAGIC   0x50445445u

typedef struct {
    uint32_t magic;
    uint32_t seen;
    uint32_t vec;
    uint32_t boot_id;
    uint64_t rip;
    uint64_t cr2;
    uint32_t reserved;
    uint32_t checksum;
} __attribute__((packed)) etdfs_panic_record_t;

typedef struct {
    uint32_t             magic;
    uint32_t             total_sectors;
    uint32_t             file_count;
    uint32_t             version;
    etdfs_panic_record_t panic;
    uint8_t              reserved[456];
} __attribute__((packed)) etdfs_superblock_t;

_Static_assert(sizeof(etdfs_panic_record_t) == 40, "etdfs_panic_record_t must be 40 bytes");
_Static_assert(sizeof(etdfs_entry_t) == 64, "etdfs_entry_t must be 64 bytes");
_Static_assert(sizeof(etdfs_superblock_t) == 512, "etdfs_superblock_t must be 512 bytes");

void etdfs_init(void);
bool etdfs_format(void);
bool etdfs_is_mounted(void);
uint8_t etdfs_drive(void);
etdfs_disk_state_t etdfs_state(void);

bool etdfs_save_panic_marker(uint32_t vec, uint64_t rip, uint64_t cr2, uint32_t boot_id);
bool etdfs_consume_panic_marker(uint32_t *out_vec, uint64_t *out_rip, uint64_t *out_cr2, uint32_t *out_boot_id);
bool etdfs_clear_panic_marker(void);

bool etdfs_mkdir(const char *path);
bool etdfs_mkfile(const char *path, const char *initial_text);
bool etdfs_write_path(const char *path, const uint8_t *data, uint32_t size);
bool etdfs_write_file(const char *name, const uint8_t *data, uint32_t size);
int32_t etdfs_read_file(const char *name, uint8_t *buffer, uint32_t max_size);
bool etdfs_cat(const char *path);
bool etdfs_rm(const char *path);
bool etdfs_mv(const char *src_path, const char *dst_path);
bool etdfs_cp(const char *src_path, const char *dst_path);
bool etdfs_cd(const char *path);
void etdfs_get_cwd_path(char *dst, size_t cap);
void etdfs_pwd(void);
void etdfs_list_path(const char *path);
void etdfs_list_files(void);

#endif
