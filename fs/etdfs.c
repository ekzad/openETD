#include "etdfs.h"
#include "ata.h"
#include "vbe.h"
#include "tty.h"
#include "string.h"

#define ETDFS_CAT_MAX_BYTES 16384u

static etdfs_superblock_t sb;
static etdfs_entry_t file_table[ETDFS_MAX_FILES];
static bool fs_mounted = false;
static uint8_t g_fs_drive = ATA_DRIVE_NONE;
static etdfs_disk_state_t g_fs_state = ETDFS_STATE_NONE;
static uint16_t g_cwd_idx = ETDFS_ROOT_IDX;
static uint32_t g_msg_vp = VP_SHELL;

static uint32_t bytes_to_sectors_safe(uint32_t bytes) {
    if (bytes == 0u) return 1u;
    return ((bytes - 1u) / ATA_SECTOR_SIZE) + 1u;
}

static void fs_err(const char *msg) {
    vp_write(g_msg_vp, "Error: ", COLOR_RED);
    vp_write(g_msg_vp, msg, COLOR_RED);
    vp_write(g_msg_vp, "\n", COLOR_RED);
}

static void fs_report_ata_error(const char *action) {
    const char *reason = ata_last_error();
    vp_write(g_msg_vp, "  [ERROR] ", COLOR_RED);
    vp_write(g_msg_vp, action, COLOR_RED);
    vp_write(g_msg_vp, ": ", COLOR_RED);
    vp_write(g_msg_vp, reason ? reason : "No additional driver details reported.", COLOR_RED);
    vp_write(g_msg_vp, "\n", COLOR_RED);
}

static bool fs_require_mounted(void) {
    if (fs_mounted && g_fs_drive < ATA_MAX_DRIVES) return true;
    if (g_fs_state == ETDFS_STATE_FOREIGN_UNTOUCHED) {
        vp_write(VP_SHELL, "openETDFS not mounted: attached disk holds foreign data and was left untouched.\n", COLOR_LIGHT_GRAY);
    } else if (g_fs_state == ETDFS_STATE_NONE) {
        vp_write(VP_SHELL, "openETDFS not mounted: running in live mode with no writable IDE/ATA disk.\n", COLOR_LIGHT_GRAY);
    } else {
        vp_write(VP_SHELL, "openETDFS is not mounted. Run 'disks' to inspect drive status.\n", COLOR_RED);
    }
    return false;
}

static bool sync_metadata(void) {
    if (g_fs_drive >= ATA_MAX_DRIVES) return false;
    sb.version = ETDFS_VERSION;
    if (!ata_write_sectors(g_fs_drive, 0, 1, &sb)) {
        fs_report_ata_error("Failed to write openETDFS superblock (LBA 0)");
        return false;
    }
    if (!ata_write_sectors(g_fs_drive, 1, ETDFS_TABLE_SECTORS, file_table)) {
        fs_report_ata_error("Failed to write openETDFS file table (LBA 1..8)");
        return false;
    }
    return true;
}

static bool is_valid_segment(const char *name) {
    if (!name || name[0] == '\0') return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    size_t len = 0;
    while (name[len] != '\0') {
        unsigned char c = (unsigned char)name[len];
        if (c < 32u || c > 126u || c == '/') return false;
        len++;
        if (len >= ETDFS_NAME_LEN) return false;
    }
    return len > 0;
}

static int find_child(uint16_t parent_idx, const char *name) {
    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        if (!file_table[i].used) continue;
        if (file_table[i].parent_idx != parent_idx) continue;
        if (strcmp(file_table[i].name, name) == 0) return i;
    }
    return -1;
}

static int find_free_slot(void) {
    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        if (!file_table[i].used) return i;
    }
    return -1;
}

static bool is_ancestor_or_self(uint16_t candidate_dir, uint16_t target_idx) {
    uint16_t cur = target_idx;
    for (int depth = 0; depth < ETDFS_MAX_FILES && cur != ETDFS_ROOT_IDX; depth++) {
        if (cur == candidate_dir) return true;
        if (cur >= ETDFS_MAX_FILES || !file_table[cur].used) break;
        cur = file_table[cur].parent_idx;
    }
    return false;
}

static bool dir_has_children(uint16_t dir_idx) {
    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        if (file_table[i].used && file_table[i].parent_idx == dir_idx) return true;
    }
    return false;
}

static bool resolve_dir_path(const char *path, uint16_t *out_idx) {
    if (!out_idx) return false;
    if (!path || path[0] == '\0') {
        *out_idx = g_cwd_idx;
        return true;
    }

    uint16_t cur = (path[0] == '/') ? ETDFS_ROOT_IDX : g_cwd_idx;
    const char *p = path;

    while (*p != '\0') {
        while (*p == '/') p++;
        if (*p == '\0') break;

        char seg[ETDFS_NAME_LEN];
        size_t n = 0;
        while (*p != '\0' && *p != '/') {
            if (n + 1u >= ETDFS_NAME_LEN) return false;
            seg[n++] = *p++;
        }
        seg[n] = '\0';

        if (strcmp(seg, ".") == 0) continue;
        if (strcmp(seg, "..") == 0) {
            if (cur != ETDFS_ROOT_IDX && cur < ETDFS_MAX_FILES && file_table[cur].used) {
                cur = file_table[cur].parent_idx;
            }
            continue;
        }

        int child = find_child(cur, seg);
        if (child < 0 || file_table[child].kind != ETDFS_KIND_DIR) {
            return false;
        }
        cur = (uint16_t)child;
    }

    *out_idx = cur;
    return true;
}

static bool resolve_parent_and_name(const char *path, uint16_t *out_parent, char out_name[ETDFS_NAME_LEN]) {
    if (!path || !out_parent || !out_name) return false;
    while (*path == ' ') path++;

    size_t len = strlen(path);
    while (len > 0 && path[len - 1] == ' ') len--;
    while (len > 1 && path[len - 1] == '/') len--;
    if (len == 0 || (len == 1 && path[0] == '/')) return false;

    size_t slash = len;
    for (size_t i = len; i > 0; i--) {
        if (path[i - 1] == '/') {
            slash = i - 1;
            break;
        }
    }

    char parent_buf[128];
    if (slash == len) {
        parent_buf[0] = '\0';
        size_t name_len = len;
        if (name_len >= ETDFS_NAME_LEN) return false;
        memcpy(out_name, path, name_len);
        out_name[name_len] = '\0';
    } else {
        size_t plen = (slash == 0) ? 1u : slash;
        if (plen >= sizeof(parent_buf)) return false;
        memcpy(parent_buf, path, plen);
        parent_buf[plen] = '\0';

        size_t name_start = slash + 1u;
        size_t name_len = len - name_start;
        if (name_len == 0 || name_len >= ETDFS_NAME_LEN) return false;
        memcpy(out_name, path + name_start, name_len);
        out_name[name_len] = '\0';
    }

    if (!is_valid_segment(out_name)) return false;
    return resolve_dir_path(parent_buf, out_parent);
}

static bool resolve_entry(const char *path, int *out_idx) {
    if (!path || !out_idx) return false;
    uint16_t parent = ETDFS_ROOT_IDX;
    char name[ETDFS_NAME_LEN];
    if (!resolve_parent_and_name(path, &parent, name)) return false;
    int idx = find_child(parent, name);
    if (idx < 0) return false;
    *out_idx = idx;
    return true;
}

static uint32_t find_next_free_lba(int ignore_slot) {
    uint32_t next_free_lba = ETDFS_DATA_START;
    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        if (i == ignore_slot || !file_table[i].used || file_table[i].kind != ETDFS_KIND_FILE) continue;
        uint32_t secs = bytes_to_sectors_safe(file_table[i].size_bytes);
        if (file_table[i].start_lba >= ETDFS_DATA_START &&
            file_table[i].start_lba <= sb.total_sectors &&
            secs <= sb.total_sectors - file_table[i].start_lba) {
            uint32_t end_lba = file_table[i].start_lba + secs;
            if (end_lba > next_free_lba) next_free_lba = end_lba;
        }
    }
    return next_free_lba;
}

static bool validate_file_table(uint32_t total_sectors, uint32_t version) {
    uint32_t actual_used = 0;
    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        file_table[i].name[ETDFS_NAME_LEN - 1] = '\0';
        if (!file_table[i].used) continue;
        actual_used++;

        if (version < 2u || file_table[i].kind == 0u) {
            file_table[i].kind = ETDFS_KIND_FILE;
            file_table[i].parent_idx = ETDFS_ROOT_IDX;
        }

        if (!is_valid_segment(file_table[i].name)) {
            return false;
        }
        if (file_table[i].kind != ETDFS_KIND_FILE && file_table[i].kind != ETDFS_KIND_DIR) {
            return false;
        }

        if (file_table[i].kind == ETDFS_KIND_FILE) {
            if (file_table[i].start_lba < ETDFS_DATA_START || file_table[i].start_lba >= total_sectors) {
                return false;
            }
            uint32_t secs = bytes_to_sectors_safe(file_table[i].size_bytes);
            if (secs > total_sectors - file_table[i].start_lba) {
                return false;
            }
        }
    }

    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        if (!file_table[i].used) continue;
        for (int j = i + 1; j < ETDFS_MAX_FILES; j++) {
            if (!file_table[j].used) continue;
            if (file_table[i].parent_idx == file_table[j].parent_idx &&
                strcmp(file_table[i].name, file_table[j].name) == 0) {
                return false;
            }
        }
        uint16_t cur = file_table[i].parent_idx;
        int steps = 0;
        while (cur != ETDFS_ROOT_IDX) {
            if (cur >= ETDFS_MAX_FILES || !file_table[cur].used || file_table[cur].kind != ETDFS_KIND_DIR) {
                return false;
            }
            if (++steps > ETDFS_MAX_FILES) {
                return false;
            }
            cur = file_table[cur].parent_idx;
        }
    }

    sb.file_count = actual_used;
    sb.version = ETDFS_VERSION;
    return true;
}

static bool g_in_panic_io = false;

static uint32_t panic_record_checksum(const etdfs_panic_record_t *r) {
    const uint8_t *p = (const uint8_t *)r;
    size_t len = sizeof(*r);
    size_t csum_off = offsetof(etdfs_panic_record_t, checksum);
    uint32_t h = 0x811C9DC5u;
    for (size_t i = 0; i < len; i++) {
        uint8_t b = (i >= csum_off && i < csum_off + sizeof(r->checksum)) ? 0u : p[i];
        h ^= b;
        h *= 0x01000193u;
    }
    return h;
}

bool etdfs_save_panic_marker(uint32_t vec, uint64_t rip, uint64_t cr2, uint32_t boot_id) {
    if (!fs_mounted || g_fs_drive >= ATA_MAX_DRIVES || g_in_panic_io) return false;
    g_in_panic_io = true;

    etdfs_panic_record_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.magic = ETDFS_PANIC_MAGIC;
    rec.seen = 1u;
    rec.vec = vec;
    rec.boot_id = boot_id;
    rec.rip = rip;
    rec.cr2 = cr2;
    rec.checksum = panic_record_checksum(&rec);

    sb.panic = rec;
    sb.version = ETDFS_VERSION;
    bool ok = ata_write_sectors(g_fs_drive, 0, 1, &sb);
    g_in_panic_io = false;
    return ok;
}

bool etdfs_consume_panic_marker(uint32_t *out_vec, uint64_t *out_rip, uint64_t *out_cr2, uint32_t *out_boot_id) {
    if (!fs_mounted || g_fs_drive >= ATA_MAX_DRIVES || g_in_panic_io) return false;
    if (sb.panic.magic != ETDFS_PANIC_MAGIC || sb.panic.seen == 0u) return false;
    if (sb.panic.checksum != panic_record_checksum(&sb.panic)) return false;

    if (out_vec) *out_vec = sb.panic.vec;
    if (out_rip) *out_rip = sb.panic.rip;
    if (out_cr2) *out_cr2 = sb.panic.cr2;
    if (out_boot_id) *out_boot_id = sb.panic.boot_id;

    g_in_panic_io = true;
    sb.panic.seen = 0u;
    sb.panic.checksum = panic_record_checksum(&sb.panic);
    (void)ata_write_sectors(g_fs_drive, 0, 1, &sb);
    g_in_panic_io = false;
    return true;
}

bool etdfs_clear_panic_marker(void) {
    if (!fs_mounted || g_fs_drive >= ATA_MAX_DRIVES || g_in_panic_io) return false;
    g_in_panic_io = true;
    memset(&sb.panic, 0, sizeof(sb.panic));
    bool ok = ata_write_sectors(g_fs_drive, 0, 1, &sb);
    g_in_panic_io = false;
    return ok;
}

bool etdfs_is_mounted(void) {
    return fs_mounted;
}

uint8_t etdfs_drive(void) {
    return g_fs_drive;
}

etdfs_disk_state_t etdfs_state(void) {
    return g_fs_state;
}

static bool format_drive(uint8_t drive) {
    ata_device_t *dev = ata_get_device(drive);
    if (!dev || !dev->present || !dev->writable || dev->sectors < ETDFS_MIN_SECTORS) {
        return false;
    }

    memset(&sb, 0, sizeof(sb));
    sb.magic = ETDFS_MAGIC;
    sb.total_sectors = dev->sectors;
    sb.file_count = 0;
    sb.version = ETDFS_VERSION;
    memset(file_table, 0, sizeof(file_table));

    g_fs_drive = drive;
    g_cwd_idx = ETDFS_ROOT_IDX;
    if (!sync_metadata()) {
        g_fs_drive = ATA_DRIVE_NONE;
        fs_mounted = false;
        return false;
    }

    ata_set_active_drive(drive);
    fs_mounted = true;
    g_fs_state = ETDFS_STATE_MOUNTED;
    return true;
}

bool etdfs_format(void) {
    uint8_t target = (g_fs_drive < ATA_MAX_DRIVES) ? g_fs_drive : ata_active_drive();
    if (target >= ATA_MAX_DRIVES) {
        vp_write(VP_SHELL, "  [ERROR] No writable ATA disk detected.\n", COLOR_RED);
        return false;
    }
    return format_drive(target);
}

void etdfs_init(void) {
    g_msg_vp = VP_TRACE;
    fs_mounted = false;
    g_fs_drive = ATA_DRIVE_NONE;
    g_fs_state = ETDFS_STATE_NONE;
    g_cwd_idx = ETDFS_ROOT_IDX;
    memset(&sb, 0, sizeof(sb));
    memset(file_table, 0, sizeof(file_table));

    uint8_t first_blank = ATA_DRIVE_NONE;
    uint8_t first_foreign = ATA_DRIVE_NONE;
    uint8_t first_small = ATA_DRIVE_NONE;
    uint8_t first_corrupt = ATA_DRIVE_NONE;
    uint8_t first_writable = ATA_DRIVE_NONE;
    bool foreign_has_mbr = false;

    uint8_t sector0[ATA_SECTOR_SIZE];

    for (uint8_t d = 0; d < ATA_MAX_DRIVES; d++) {
        ata_device_t *dev = ata_get_device(d);
        if (!dev || !dev->present || !dev->writable) continue;
        if (first_writable == ATA_DRIVE_NONE) first_writable = d;

        if (dev->sectors < ETDFS_MIN_SECTORS) {
            if (first_small == ATA_DRIVE_NONE) first_small = d;
            continue;
        }

        if (!ata_read_sectors(d, 0, 1, sector0)) {
            continue;
        }

        etdfs_superblock_t candidate;
        memcpy(&candidate, sector0, sizeof(candidate));

        if (candidate.magic == ETDFS_MAGIC) {
            if (candidate.total_sectors < ETDFS_MIN_SECTORS || candidate.total_sectors > dev->sectors) {
                if (first_corrupt == ATA_DRIVE_NONE) first_corrupt = d;
                continue;
            }
            if (!ata_read_sectors(d, 1, ETDFS_TABLE_SECTORS, file_table)) {
                if (first_corrupt == ATA_DRIVE_NONE) first_corrupt = d;
                continue;
            }
            sb = candidate;
            if (!validate_file_table(sb.total_sectors, sb.version)) {
                memset(&sb, 0, sizeof(sb));
                memset(file_table, 0, sizeof(file_table));
                if (first_corrupt == ATA_DRIVE_NONE) first_corrupt = d;
                continue;
            }

            g_fs_drive = d;
            g_cwd_idx = ETDFS_ROOT_IDX;
            ata_set_active_drive(d);
            fs_mounted = true;
            g_fs_state = ETDFS_STATE_MOUNTED;

            char size_buf[24];
            ata_format_size(sb.total_sectors, size_buf, sizeof(size_buf));
            vp_write(VP_TRACE, "  openETDFS v2 mounted on ", COLOR_WHITE);
            vp_write(VP_TRACE, ata_drive_name(d), COLOR_LIGHT_GRAY);
            vp_write(VP_TRACE, " (", COLOR_WHITE);
            vp_print_dec(VP_TRACE, sb.file_count, COLOR_WHITE);
            vp_write(VP_TRACE, " entries, ", COLOR_WHITE);
            vp_write(VP_TRACE, size_buf, COLOR_WHITE);
            vp_write(VP_TRACE, ")\n", COLOR_WHITE);
            g_msg_vp = VP_SHELL;
            return;
        }

        if (ata_is_sector_blank(sector0)) {
            if (first_blank == ATA_DRIVE_NONE) first_blank = d;
        } else {
            if (first_foreign == ATA_DRIVE_NONE) {
                first_foreign = d;
                foreign_has_mbr = ata_has_boot_sig(sector0);
            }
        }
    }

    if (first_blank != ATA_DRIVE_NONE) {
        ata_device_t *dev = ata_get_device(first_blank);
        char size_buf[24];
        ata_format_size(dev->sectors, size_buf, sizeof(size_buf));
        vp_write(VP_TRACE, "  Blank ", COLOR_WHITE);
        vp_write(VP_TRACE, size_buf, COLOR_WHITE);
        vp_write(VP_TRACE, " disk on ", COLOR_WHITE);
        vp_write(VP_TRACE, ata_drive_name(first_blank), COLOR_LIGHT_GRAY);
        vp_write(VP_TRACE, ". Initializing openETDFS... ", COLOR_WHITE);
        if (format_drive(first_blank)) {
            vp_write(VP_TRACE, "OK\n", COLOR_LIGHT_GRAY);
        } else {
            g_fs_state = ETDFS_STATE_CORRUPT;
        }
        g_msg_vp = VP_SHELL;
        return;
    }

    if (first_foreign != ATA_DRIVE_NONE) {
        g_fs_state = ETDFS_STATE_FOREIGN_UNTOUCHED;
        ata_set_active_drive(first_foreign);
        vp_write(VP_TRACE, "  [INFO] ", COLOR_LIGHT_GRAY);
        vp_write(VP_TRACE, ata_drive_name(first_foreign), COLOR_WHITE);
        vp_write(VP_TRACE, foreign_has_mbr
            ? " contains an existing MBR/partitioned disk; left untouched for safety.\n"
            : " contains non-openETDFS data; left untouched for safety.\n", COLOR_LIGHT_GRAY);
        g_msg_vp = VP_SHELL;
        return;
    }

    if (first_corrupt != ATA_DRIVE_NONE) {
        g_fs_state = ETDFS_STATE_CORRUPT;
        ata_set_active_drive(first_corrupt);
        vp_write(VP_TRACE, "  [WARN] ", COLOR_RED);
        vp_write(VP_TRACE, ata_drive_name(first_corrupt), COLOR_RED);
        vp_write(VP_TRACE, " has invalid openETDFS metadata; mount skipped.\n", COLOR_RED);
        g_msg_vp = VP_SHELL;
        return;
    }

    if (first_small != ATA_DRIVE_NONE) {
        g_fs_state = ETDFS_STATE_TOO_SMALL;
        ata_set_active_drive(first_small);
        vp_write(VP_TRACE, "  [INFO] ", COLOR_LIGHT_GRAY);
        vp_write(VP_TRACE, ata_drive_name(first_small), COLOR_WHITE);
        vp_write(VP_TRACE, " is too small for openETDFS; running in live mode.\n", COLOR_LIGHT_GRAY);
        g_msg_vp = VP_SHELL;
        return;
    }

    if (first_writable != ATA_DRIVE_NONE) {
        ata_set_active_drive(first_writable);
    }
    vp_write(VP_TRACE, "  Running in live mode (no writable disk attached; shell works normally).\n", COLOR_GRAY);
    g_msg_vp = VP_SHELL;
}

bool etdfs_mkdir(const char *path) {
    if (!fs_require_mounted()) return false;
    uint16_t parent = ETDFS_ROOT_IDX;
    char name[ETDFS_NAME_LEN];
    if (!resolve_parent_and_name(path, &parent, name)) {
        fs_err("Invalid directory path or name (max 31 chars, parent must exist).");
        return false;
    }
    if (find_child(parent, name) >= 0) {
        fs_err("An entry with that name already exists.");
        return false;
    }
    int slot = find_free_slot();
    if (slot < 0) {
        fs_err("File table full (64 entries max).");
        return false;
    }

    memset(&file_table[slot], 0, sizeof(etdfs_entry_t));
    memcpy(file_table[slot].name, name, strlen(name));
    file_table[slot].used = 1u;
    file_table[slot].kind = ETDFS_KIND_DIR;
    file_table[slot].parent_idx = parent;
    sb.file_count++;

    if (!sync_metadata()) {
        memset(&file_table[slot], 0, sizeof(etdfs_entry_t));
        sb.file_count--;
        return false;
    }
    return true;
}

bool etdfs_write_path(const char *path, const uint8_t *data, uint32_t size) {
    if (!fs_require_mounted()) return false;
    if (size > 0 && !data) {
        fs_err("Null data buffer passed to write.");
        return false;
    }

    uint16_t parent = ETDFS_ROOT_IDX;
    char name[ETDFS_NAME_LEN];
    if (!resolve_parent_and_name(path, &parent, name)) {
        fs_err("Invalid file path or name (max 31 chars, parent must exist).");
        return false;
    }

    int existing = find_child(parent, name);
    if (existing >= 0 && file_table[existing].kind != ETDFS_KIND_FILE) {
        fs_err("Target path is a directory.");
        return false;
    }

    int slot = existing;
    if (slot < 0) {
        slot = find_free_slot();
        if (slot < 0) {
            fs_err("File table full (64 entries max).");
            return false;
        }
    }

    uint32_t sectors_needed = bytes_to_sectors_safe(size);
    uint32_t target_lba = 0;
    if (existing >= 0) {
        uint32_t old_secs = bytes_to_sectors_safe(file_table[existing].size_bytes);
        if (sectors_needed <= old_secs) {
            target_lba = file_table[existing].start_lba;
        }
    }
    if (target_lba == 0) {
        target_lba = find_next_free_lba(existing);
    }

    if (target_lba >= sb.total_sectors || sectors_needed > sb.total_sectors - target_lba) {
        fs_err("Insufficient disk space for file.");
        return false;
    }

    uint8_t sector_buf[ATA_SECTOR_SIZE];
    for (uint32_t s = 0; s < sectors_needed; s++) {
        memset(sector_buf, 0, sizeof(sector_buf));
        uint32_t offset = s * ATA_SECTOR_SIZE;
        uint32_t chunk = (size > offset) ? (size - offset) : 0u;
        if (chunk > ATA_SECTOR_SIZE) chunk = ATA_SECTOR_SIZE;
        if (chunk > 0) memcpy(sector_buf, data + offset, chunk);

        if (!ata_write_sectors(g_fs_drive, target_lba + s, 1, sector_buf)) {
            fs_report_ata_error("Failed writing openETDFS data block");
            return false;
        }
    }

    if (existing < 0) sb.file_count++;

    memset(&file_table[slot], 0, sizeof(etdfs_entry_t));
    memcpy(file_table[slot].name, name, strlen(name));
    file_table[slot].start_lba = target_lba;
    file_table[slot].size_bytes = size;
    file_table[slot].used = 1u;
    file_table[slot].kind = ETDFS_KIND_FILE;
    file_table[slot].parent_idx = parent;

    return sync_metadata();
}

bool etdfs_mkfile(const char *path, const char *initial_text) {
    if (!initial_text) initial_text = "";
    return etdfs_write_path(path, (const uint8_t *)initial_text, (uint32_t)strlen(initial_text));
}

bool etdfs_write_file(const char *name, const uint8_t *data, uint32_t size) {
    return etdfs_write_path(name, data, size);
}

int32_t etdfs_read_file(const char *name, uint8_t *buffer, uint32_t max_size) {
    if (!fs_mounted || g_fs_drive >= ATA_MAX_DRIVES || !name || !buffer) return -1;

    int idx = -1;
    if (!resolve_entry(name, &idx) || file_table[idx].kind != ETDFS_KIND_FILE) return -1;

    uint32_t to_read = file_table[idx].size_bytes;
    if (to_read > max_size) to_read = max_size;

    uint32_t sectors = (to_read == 0u) ? 0u : bytes_to_sectors_safe(to_read);
    if (file_table[idx].start_lba < ETDFS_DATA_START ||
        file_table[idx].start_lba >= sb.total_sectors ||
        sectors > sb.total_sectors - file_table[idx].start_lba) {
        return -1;
    }

    uint8_t sector_buf[ATA_SECTOR_SIZE];
    uint32_t copied = 0;

    for (uint32_t s = 0; s < sectors; s++) {
        if (!ata_read_sectors(g_fs_drive, file_table[idx].start_lba + s, 1, sector_buf)) {
            fs_report_ata_error("Failed reading openETDFS data block");
            return -1;
        }
        uint32_t chunk = to_read - copied;
        if (chunk > ATA_SECTOR_SIZE) chunk = ATA_SECTOR_SIZE;
        memcpy(buffer + copied, sector_buf, chunk);
        copied += chunk;
    }
    return (int32_t)copied;
}

bool etdfs_cat(const char *path) {
    if (!fs_require_mounted()) return false;
    int idx = -1;
    if (!resolve_entry(path, &idx)) {
        fs_err("File not found.");
        return false;
    }
    if (file_table[idx].kind != ETDFS_KIND_FILE) {
        fs_err("Cannot cat a directory.");
        return false;
    }

    uint32_t size = file_table[idx].size_bytes;
    if (size == 0) {
        vp_write(VP_SHELL, "(empty file)\n", COLOR_GRAY);
        return true;
    }

    bool truncated = false;
    if (size > ETDFS_CAT_MAX_BYTES) {
        size = ETDFS_CAT_MAX_BYTES;
        truncated = true;
    }

    uint32_t sectors = bytes_to_sectors_safe(size);
    if (file_table[idx].start_lba < ETDFS_DATA_START ||
        file_table[idx].start_lba >= sb.total_sectors ||
        sectors > sb.total_sectors - file_table[idx].start_lba) {
        fs_err("File block pointer is out of bounds.");
        return false;
    }

    uint8_t sector_buf[ATA_SECTOR_SIZE];
    char out_buf[ATA_SECTOR_SIZE + 1];
    uint32_t remaining = size;
    char last_ch = '\n';

    for (uint32_t s = 0; s < sectors && remaining > 0; s++) {
        if (!ata_read_sectors(g_fs_drive, file_table[idx].start_lba + s, 1, sector_buf)) {
            fs_report_ata_error("Failed reading file sector");
            return false;
        }
        uint32_t chunk = (remaining > ATA_SECTOR_SIZE) ? ATA_SECTOR_SIZE : remaining;
        for (uint32_t i = 0; i < chunk; i++) {
            uint8_t b = sector_buf[i];
            if (b == '\n' || b == '\t' || (b >= 32u && b <= 126u)) {
                out_buf[i] = (char)b;
            } else if (b == '\r') {
                out_buf[i] = ' ';
            } else {
                out_buf[i] = '.';
            }
            last_ch = out_buf[i];
        }
        out_buf[chunk] = '\0';
        vp_write(VP_SHELL, out_buf, COLOR_WHITE);
        remaining -= chunk;
    }

    if (last_ch != '\n') vp_write(VP_SHELL, "\n", COLOR_WHITE);
    if (truncated) {
        vp_write(VP_SHELL, "[truncated at 16 KB]\n", COLOR_GRAY);
    }
    return true;
}

bool etdfs_rm(const char *path) {
    if (!fs_require_mounted()) return false;
    int idx = -1;
    if (!resolve_entry(path, &idx)) {
        fs_err("File or directory not found.");
        return false;
    }
    if (file_table[idx].kind == ETDFS_KIND_DIR) {
        if (is_ancestor_or_self((uint16_t)idx, g_cwd_idx)) {
            fs_err("Cannot remove the current working directory or its parent.");
            return false;
        }
        if (dir_has_children((uint16_t)idx)) {
            fs_err("Directory is not empty.");
            return false;
        }
    }

    etdfs_entry_t backup = file_table[idx];
    memset(&file_table[idx], 0, sizeof(etdfs_entry_t));
    if (sb.file_count > 0) sb.file_count--;

    if (!sync_metadata()) {
        file_table[idx] = backup;
        sb.file_count++;
        return false;
    }
    return true;
}

bool etdfs_mv(const char *src_path, const char *dst_path) {
    if (!fs_require_mounted()) return false;
    int src_idx = -1;
    if (!resolve_entry(src_path, &src_idx)) {
        fs_err("Source path not found.");
        return false;
    }

    uint16_t dst_parent = ETDFS_ROOT_IDX;
    char dst_name[ETDFS_NAME_LEN];

    uint16_t maybe_dir = ETDFS_ROOT_IDX;
    if (resolve_dir_path(dst_path, &maybe_dir)) {
        dst_parent = maybe_dir;
        memcpy(dst_name, file_table[src_idx].name, ETDFS_NAME_LEN);
    } else if (!resolve_parent_and_name(dst_path, &dst_parent, dst_name)) {
        fs_err("Invalid destination path or name.");
        return false;
    }

    if (file_table[src_idx].kind == ETDFS_KIND_DIR && is_ancestor_or_self((uint16_t)src_idx, dst_parent)) {
        fs_err("Cannot move a directory into itself or a subdirectory.");
        return false;
    }

    int existing = find_child(dst_parent, dst_name);
    if (existing >= 0 && existing != src_idx) {
        fs_err("Destination already exists.");
        return false;
    }

    etdfs_entry_t backup = file_table[src_idx];
    memset(file_table[src_idx].name, 0, ETDFS_NAME_LEN);
    memcpy(file_table[src_idx].name, dst_name, strlen(dst_name));
    file_table[src_idx].parent_idx = dst_parent;

    if (!sync_metadata()) {
        file_table[src_idx] = backup;
        return false;
    }
    return true;
}

bool etdfs_cp(const char *src_path, const char *dst_path) {
    if (!fs_require_mounted()) return false;
    int src_idx = -1;
    if (!resolve_entry(src_path, &src_idx)) {
        fs_err("Source file not found.");
        return false;
    }
    if (file_table[src_idx].kind != ETDFS_KIND_FILE) {
        fs_err("Cannot copy a directory.");
        return false;
    }

    uint16_t dst_parent = ETDFS_ROOT_IDX;
    char dst_name[ETDFS_NAME_LEN];
    uint16_t maybe_dir = ETDFS_ROOT_IDX;
    if (resolve_dir_path(dst_path, &maybe_dir)) {
        dst_parent = maybe_dir;
        memcpy(dst_name, file_table[src_idx].name, ETDFS_NAME_LEN);
    } else if (!resolve_parent_and_name(dst_path, &dst_parent, dst_name)) {
        fs_err("Invalid destination path or name.");
        return false;
    }

    int existing = find_child(dst_parent, dst_name);
    if (existing == src_idx) {
        fs_err("Source and destination are the same file.");
        return false;
    }
    if (existing >= 0 && file_table[existing].kind != ETDFS_KIND_FILE) {
        fs_err("Destination is a directory.");
        return false;
    }

    int slot = existing;
    if (slot < 0) {
        slot = find_free_slot();
        if (slot < 0) {
            fs_err("File table full (64 entries max).");
            return false;
        }
    }

    uint32_t size = file_table[src_idx].size_bytes;
    uint32_t sectors_needed = bytes_to_sectors_safe(size);
    uint32_t target_lba = find_next_free_lba(existing);
    if (target_lba >= sb.total_sectors || sectors_needed > sb.total_sectors - target_lba) {
        fs_err("Insufficient disk space to copy file.");
        return false;
    }

    uint8_t sector_buf[ATA_SECTOR_SIZE];
    uint32_t src_lba = file_table[src_idx].start_lba;
    for (uint32_t s = 0; s < sectors_needed; s++) {
        if (!ata_read_sectors(g_fs_drive, src_lba + s, 1, sector_buf)) {
            fs_report_ata_error("Failed reading source file during copy");
            return false;
        }
        if (!ata_write_sectors(g_fs_drive, target_lba + s, 1, sector_buf)) {
            fs_report_ata_error("Failed writing destination file during copy");
            return false;
        }
    }

    if (existing < 0) sb.file_count++;
    memset(&file_table[slot], 0, sizeof(etdfs_entry_t));
    memcpy(file_table[slot].name, dst_name, strlen(dst_name));
    file_table[slot].start_lba = target_lba;
    file_table[slot].size_bytes = size;
    file_table[slot].used = 1u;
    file_table[slot].kind = ETDFS_KIND_FILE;
    file_table[slot].parent_idx = dst_parent;

    return sync_metadata();
}

bool etdfs_cd(const char *path) {
    if (!fs_require_mounted()) return false;
    if (!path || path[0] == '\0') {
        g_cwd_idx = ETDFS_ROOT_IDX;
        return true;
    }
    uint16_t target = ETDFS_ROOT_IDX;
    if (!resolve_dir_path(path, &target)) {
        fs_err("Directory not found.");
        return false;
    }
    g_cwd_idx = target;
    return true;
}

static void format_dir_path(uint16_t dir_idx, char *dst, size_t cap) {
    if (!dst || cap < 2) return;
    if (dir_idx == ETDFS_ROOT_IDX) {
        dst[0] = '/';
        dst[1] = '\0';
        return;
    }

    uint16_t chain[ETDFS_MAX_FILES];
    int depth = 0;
    uint16_t cur = dir_idx;
    while (cur != ETDFS_ROOT_IDX && depth < ETDFS_MAX_FILES) {
        if (cur >= ETDFS_MAX_FILES || !file_table[cur].used) break;
        chain[depth++] = cur;
        cur = file_table[cur].parent_idx;
    }

    size_t pos = 0;
    dst[0] = '\0';
    for (int i = depth - 1; i >= 0; i--) {
        if (pos + 1u >= cap) break;
        dst[pos++] = '/';
        const char *name = file_table[chain[i]].name;
        for (size_t k = 0; name[k] != '\0' && pos + 1u < cap; k++) {
            dst[pos++] = name[k];
        }
    }
    if (pos == 0) dst[pos++] = '/';
    dst[pos] = '\0';
}

void etdfs_get_cwd_path(char *dst, size_t cap) {
    if (!dst || cap < 2) return;
    if (!fs_mounted || g_fs_drive >= ATA_MAX_DRIVES) {
        const char *live = "live";
        size_t i = 0;
        while (live[i] != '\0' && i + 1u < cap) {
            dst[i] = live[i];
            i++;
        }
        dst[i] = '\0';
        return;
    }
    format_dir_path(g_cwd_idx, dst, cap);
}

void etdfs_pwd(void) {
    if (!fs_require_mounted()) return;
    char path[VP_LINE_LEN];
    format_dir_path(g_cwd_idx, path, sizeof(path));
    vp_write(VP_SHELL, path, COLOR_WHITE);
    vp_write(VP_SHELL, "\n", COLOR_WHITE);
}

void etdfs_list_path(const char *path) {
    if (!fs_require_mounted()) return;
    uint16_t dir_idx = g_cwd_idx;
    if (path && path[0] != '\0') {
        if (!resolve_dir_path(path, &dir_idx)) {
            fs_err("Directory not found.");
            return;
        }
    }

    char dir_path[VP_LINE_LEN];
    format_dir_path(dir_idx, dir_path, sizeof(dir_path));
    vp_write(VP_SHELL, dir_path, COLOR_LIGHT_GRAY);
    vp_write(VP_SHELL, ":\n", COLOR_LIGHT_GRAY);

    uint32_t shown = 0;
    for (int i = 0; i < ETDFS_MAX_FILES; i++) {
        if (!file_table[i].used || file_table[i].parent_idx != dir_idx) continue;
        shown++;
        if (file_table[i].kind == ETDFS_KIND_DIR) {
            vp_write(VP_SHELL, "  [DIR]  ", COLOR_LIGHT_GRAY);
            vp_write(VP_SHELL, file_table[i].name, COLOR_WHITE);
            vp_write(VP_SHELL, "/\n", COLOR_WHITE);
        } else {
            vp_write(VP_SHELL, "  [FILE] ", COLOR_GRAY);
            vp_write(VP_SHELL, file_table[i].name, COLOR_WHITE);
            vp_write(VP_SHELL, "  (", COLOR_GRAY);
            vp_print_dec(VP_SHELL, file_table[i].size_bytes, COLOR_GRAY);
            vp_write(VP_SHELL, " B)\n", COLOR_GRAY);
        }
    }

    if (shown == 0) {
        vp_write(VP_SHELL, "  (empty)\n", COLOR_GRAY);
    }
}

void etdfs_list_files(void) {
    etdfs_list_path(NULL);
}
