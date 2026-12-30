#include "blackbox.h"
#include "limine.h"
#include "etdfs.h"
#include "tty.h"
#include "vbe.h"

extern volatile struct limine_hhdm_request openetd_hhdm_request;
extern volatile struct limine_memmap_request openetd_memmap_request;

__attribute__((section(".noinit"), aligned(4096)))
static bb_state_t g_bb_fallback;

static bb_state_t *g_bb = &g_bb_fallback;
static uint64_t g_phys_addr = 0;
static bool g_persistent_ram = false;

static uint32_t g_prev_valid = 0;
static uint32_t g_prev_panic_seen = 0;
static uint32_t g_prev_panic_vec = 0;
static uint64_t g_prev_panic_rip = 0;
static uint64_t g_prev_panic_cr2 = 0;
static bool g_disk_panic_recovered = false;
static bool g_panicking = false;
static const char *g_recovery_note = NULL;

static inline uint64_t read_tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static bool range_in_usable_memmap(uint64_t addr, uint64_t size) {
    volatile struct limine_memmap_response *resp = openetd_memmap_request.response;
    if (!resp || !resp->entries || resp->entry_count == 0 || size == 0) return false;
    if (addr > UINT64_MAX - size) return false;

    for (uint64_t i = 0; i < resp->entry_count; i++) {
        const struct limine_memmap_entry *e = resp->entries[i];
        if (!e || e->type != LIMINE_MEMMAP_USABLE) continue;
        if (e->length < size || e->base > UINT64_MAX - e->length) continue;
        if (addr >= e->base && (addr - e->base) <= (e->length - size)) {
            return true;
        }
    }
    return false;
}

static void select_backing_buffer(void) {
    g_bb = &g_bb_fallback;
    g_phys_addr = 0;
    g_persistent_ram = false;

    volatile struct limine_hhdm_response *hhdm = openetd_hhdm_request.response;
    if (!hhdm || hhdm->offset == 0) return;

    static const uint64_t candidates[] = {
        0x04000000ull,
        0x02000000ull,
        0x01000000ull,
        0x00800000ull
    };
    uint64_t need = (uint64_t)((sizeof(bb_state_t) + 4095u) & ~((size_t)4095u));

    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        uint64_t phys = candidates[i];
        if (hhdm->offset > UINT64_MAX - phys) continue;
        if (!range_in_usable_memmap(phys, need)) continue;

        g_bb = (bb_state_t *)(uintptr_t)(hhdm->offset + phys);
        g_phys_addr = phys;
        g_persistent_ram = true;
        return;
    }
}

static uint32_t bb_checksum(const bb_state_t *s) {
    const uint8_t *p = (const uint8_t *)s;
    uint32_t h = 0x811C9DC5u;
    size_t len = sizeof(*s);
    size_t csum_off = offsetof(bb_state_t, checksum);

    for (size_t i = 0; i < len; i++) {
        uint8_t b = (i >= csum_off && i < csum_off + sizeof(s->checksum)) ? 0u : p[i];
        h ^= b;
        h *= 0x01000193u;
    }
    return h;
}

const char *blackbox_event_name(uint16_t kind) {
    switch (kind) {
        case BB_EV_BOOT:      return "BOOT";
        case BB_EV_IRQ:       return "IRQ";
        case BB_EV_ATA_READ:  return "ATA_R";
        case BB_EV_ATA_WRITE: return "ATA_W";
        case BB_EV_FS_MOUNT:  return "MOUNT";
        case BB_EV_PANIC:     return "PANIC";
        case BB_EV_REBOOT:    return "REBOOT";
        case BB_EV_CLEAR:     return "CLEAR";
        default:              return "NONE";
    }
}

static void append_str(char *dst, size_t cap, size_t *pos, const char *src) {
    while (*src && *pos + 1 < cap) {
        dst[(*pos)++] = *src++;
    }
    dst[*pos] = '\0';
}

static void append_u32(char *dst, size_t cap, size_t *pos, uint32_t v) {
    char buf[16];
    size_t n = 0;
    if (v == 0) {
        buf[n++] = '0';
    } else {
        while (v > 0 && n < sizeof(buf)) {
            buf[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0) {
        char ch[2] = { buf[--n], '\0' };
        append_str(dst, cap, pos, ch);
    }
}

static void append_hex32(char *dst, size_t cap, size_t *pos, uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[9];
    for (int i = 7; i >= 0; i--) {
        buf[7 - i] = hex[(v >> (i * 4)) & 0xFu];
    }
    buf[8] = '\0';
    append_str(dst, cap, pos, buf);
}

static void append_hex64(char *dst, size_t cap, size_t *pos, uint64_t v) {
    append_hex32(dst, cap, pos, (uint32_t)(v >> 32));
    append_hex32(dst, cap, pos, (uint32_t)(v & 0xFFFFFFFFu));
}

static void bb_format_entry(char *dst, size_t cap, const bb_entry_t *e) {
    size_t pos = 0;
    dst[0] = '\0';
    append_str(dst, cap, &pos, "[b");
    append_u32(dst, cap, &pos, e->boot_id);
    append_str(dst, cap, &pos, " #");
    append_u32(dst, cap, &pos, e->seq);
    append_str(dst, cap, &pos, "] ");
    append_str(dst, cap, &pos, blackbox_event_name(e->kind));
    if (e->kind == BB_EV_PANIC) {
        append_str(dst, cap, &pos, " vec=0x");
        append_hex32(dst, cap, &pos, (uint32_t)(e->arg0 & 0xFFFFFFFFu));
        append_str(dst, cap, &pos, " rip=0x");
        append_hex32(dst, cap, &pos, (uint32_t)(e->rip & 0xFFFFFFFFu));
        if (e->arg1 != 0) {
            append_str(dst, cap, &pos, " cr2=0x");
            append_hex32(dst, cap, &pos, (uint32_t)(e->arg1 & 0xFFFFFFFFu));
        }
    } else if (e->kind == BB_EV_BOOT) {
        append_str(dst, cap, &pos, e->flags ? " warm" : " cold");
        if (e->flags && e->arg0 != 0) {
            append_str(dst, cap, &pos, " prev_vec=0x");
            append_hex32(dst, cap, &pos, (uint32_t)(e->arg0 & 0xFFFFFFFFu));
        }
    } else {
        append_str(dst, cap, &pos, " arg0=0x");
        append_hex32(dst, cap, &pos, (uint32_t)(e->arg0 & 0xFFFFFFFFu));
        if (e->rip != 0) {
            append_str(dst, cap, &pos, " rip=0x");
            append_hex32(dst, cap, &pos, (uint32_t)(e->rip & 0xFFFFFFFFu));
        }
    }
    append_str(dst, cap, &pos, "\n");
}

static void replay_to_vp_box(void) {
    if (!g_bb || g_bb->count == 0) return;
    uint32_t total = g_bb->count;
    uint32_t start = (g_bb->write_idx + BB_CAPACITY - total) % BB_CAPACITY;
    char line[VP_LINE_LEN];
    for (uint32_t i = 0; i < total; i++) {
        const bb_entry_t *e = &g_bb->entries[(start + i) % BB_CAPACITY];
        bb_format_entry(line, sizeof(line), e);
        vp_write(VP_BOX, line, (e->kind == BB_EV_PANIC) ? COLOR_RED : COLOR_LIGHT_GRAY);
    }
}

void blackbox_clear(void) {
    uint8_t *p = (uint8_t *)g_bb;
    for (size_t i = 0; i < sizeof(*g_bb); i++) p[i] = 0;
    g_bb->magic = BB_MAGIC;
    g_bb->version = BB_VERSION;
    g_bb->boot_id = 1u;
    g_bb->seq_next = 0u;
    g_bb->checksum = bb_checksum(g_bb);
    __asm__ volatile ("mfence" : : : "memory");
    (void)etdfs_clear_panic_marker();
}

void blackbox_init(void) {
    g_prev_valid = 0;
    g_prev_panic_seen = 0;
    g_prev_panic_vec = 0;
    g_prev_panic_rip = 0;
    g_prev_panic_cr2 = 0;
    g_disk_panic_recovered = false;
    g_panicking = false;
    g_recovery_note = NULL;

    select_backing_buffer();

    if (g_bb->magic != BB_MAGIC) {
        g_recovery_note = g_persistent_ram
            ? "Blackbox reserved RAM had no ETDB signature (cold boot); initialized fresh ring buffer."
            : "Blackbox running in .noinit fallback (HHDM/memmap slot unavailable); initialized fresh buffer.";
    } else if (g_bb->version != BB_VERSION) {
        g_recovery_note = "Blackbox format version mismatch; initialized fresh ring buffer.";
    } else if (g_bb->write_idx >= BB_CAPACITY || g_bb->count > BB_CAPACITY) {
        g_recovery_note = "Blackbox ring indices were out of bounds; initialized fresh ring buffer.";
    } else if (g_bb->checksum != bb_checksum(g_bb)) {
        g_recovery_note = "Blackbox checksum failed (incomplete write or cleared RAM); initialized fresh ring buffer.";
    } else {
        g_prev_valid = 1;
        g_prev_panic_seen = g_bb->panic_seen;
        g_prev_panic_vec = g_bb->last_panic_vec;
        g_prev_panic_rip = g_bb->last_panic_rip;
        g_prev_panic_cr2 = g_bb->last_panic_cr2;
    }

    if (g_prev_valid) {
        g_bb->boot_id++;
        g_bb->panic_seen = 0u;
        g_bb->checksum = bb_checksum(g_bb);
        replay_to_vp_box();
    } else {
        blackbox_clear();
    }

    blackbox_log(BB_EV_BOOT, (uint16_t)g_prev_valid, g_prev_panic_vec, g_prev_panic_cr2, g_prev_panic_rip);
}

void blackbox_log(bb_event_kind_t kind, uint16_t flags, uint64_t arg0, uint64_t arg1, uint64_t rip) {
    if (!g_bb || g_panicking) return;
    uint32_t idx = g_bb->write_idx % BB_CAPACITY;
    bb_entry_t *e = &g_bb->entries[idx];

    e->tsc     = read_tsc();
    e->seq     = ++g_bb->seq_next;
    e->boot_id = g_bb->boot_id;
    e->kind    = (uint16_t)kind;
    e->flags   = flags;
    e->arg0    = arg0;
    e->arg1    = arg1;
    e->rip     = rip;

    g_bb->write_idx = (idx + 1u) % BB_CAPACITY;
    if (g_bb->count < BB_CAPACITY) {
        g_bb->count++;
    }
    g_bb->checksum = bb_checksum(g_bb);
    __asm__ volatile ("mfence" : : : "memory");

    char line[VP_LINE_LEN];
    bb_format_entry(line, sizeof(line), e);
    vp_write(VP_BOX, line, (kind == BB_EV_PANIC) ? COLOR_RED : COLOR_LIGHT_GRAY);
}

void blackbox_sync_disk_panic(void) {
    uint32_t d_vec = 0;
    uint64_t d_rip = 0;
    uint64_t d_cr2 = 0;
    uint32_t d_boot = 0;
    if (!etdfs_consume_panic_marker(&d_vec, &d_rip, &d_cr2, &d_boot)) return;

    if (!g_prev_panic_seen) {
        g_prev_valid = 1;
        g_prev_panic_seen = 1;
        g_prev_panic_vec = d_vec;
        g_prev_panic_rip = d_rip;
        g_prev_panic_cr2 = d_cr2;
        g_disk_panic_recovered = true;
        g_recovery_note = "Panic marker recovered from openETDFS disk (RAM was cleared across reset).";

        if (g_bb) {
            bb_entry_t rec;
            rec.tsc = read_tsc();
            rec.seq = ++g_bb->seq_next;
            rec.boot_id = d_boot;
            rec.kind = BB_EV_PANIC;
            rec.flags = 1u;
            rec.arg0 = d_vec;
            rec.arg1 = d_cr2;
            rec.rip = d_rip;

            uint32_t idx = g_bb->write_idx % BB_CAPACITY;
            g_bb->entries[idx] = rec;
            g_bb->write_idx = (idx + 1u) % BB_CAPACITY;
            if (g_bb->count < BB_CAPACITY) g_bb->count++;
            g_bb->checksum = bb_checksum(g_bb);
            __asm__ volatile ("mfence" : : : "memory");

            char line[VP_LINE_LEN];
            bb_format_entry(line, sizeof(line), &rec);
            vp_write(VP_BOX, line, COLOR_RED);
        }
    }
}

void blackbox_mark_panic(uint32_t vec, uint64_t rip, uint64_t cr2) {
    if (!g_bb) return;
    uint32_t boot = g_bb->boot_id;
    g_bb->panic_seen = 1u;
    g_bb->last_panic_vec = vec;
    g_bb->last_panic_rip = rip;
    g_bb->last_panic_cr2 = cr2;
    if (!g_panicking) {
        blackbox_log(BB_EV_PANIC, 0, vec, cr2, rip);
        g_panicking = true;
    }
    __asm__ volatile ("mfence" : : : "memory");
    (void)etdfs_save_panic_marker(vec, rip, cr2, boot);
}

int blackbox_had_previous_panic(uint32_t *out_vec, uint64_t *out_rip, uint64_t *out_cr2) {
    if (!g_prev_valid || !g_prev_panic_seen) return 0;
    if (out_vec) *out_vec = g_prev_panic_vec;
    if (out_rip) *out_rip = g_prev_panic_rip;
    if (out_cr2) *out_cr2 = g_prev_panic_cr2;
    return 1;
}

const char *blackbox_recovery_note(void) {
    return g_recovery_note;
}

uint32_t blackbox_count(void) {
    return g_bb ? g_bb->count : 0u;
}

uint32_t blackbox_boot_id(void) {
    return g_bb ? g_bb->boot_id : 0u;
}

uint64_t blackbox_phys_addr(void) {
    return g_phys_addr;
}

bool blackbox_is_persistent_ram(void) {
    return g_persistent_ram;
}

void blackbox_print_status(void) {
    char buf[160];
    size_t pos = 0;
    buf[0] = '\0';

    vp_write(VP_SHELL, "ETDB blackbox status:\n", COLOR_LIGHT_GRAY);

    append_str(buf, sizeof(buf), &pos, "  backing : ");
    if (g_persistent_ram) {
        append_str(buf, sizeof(buf), &pos, "HHDM RAM phys 0x");
        append_hex64(buf, sizeof(buf), &pos, g_phys_addr);
        append_str(buf, sizeof(buf), &pos, etdfs_is_mounted() ? " + openETDFS disk\n" : " (RAM only)\n");
    } else {
        append_str(buf, sizeof(buf), &pos, etdfs_is_mounted() ? ".noinit + openETDFS disk\n" : ".noinit fallback (RAM only)\n");
    }
    vp_write(VP_SHELL, buf, COLOR_WHITE);

    if (g_disk_panic_recovered) {
        vp_write(VP_SHELL, "  source  : recovered from openETDFS after RAM reset\n", COLOR_LIGHT_GRAY);
    }

    pos = 0;
    buf[0] = '\0';
    append_str(buf, sizeof(buf), &pos, "  boot id : ");
    append_u32(buf, sizeof(buf), &pos, g_bb->boot_id);
    append_str(buf, sizeof(buf), &pos, "  |  entries: ");
    append_u32(buf, sizeof(buf), &pos, g_bb->count);
    append_str(buf, sizeof(buf), &pos, "/");
    append_u32(buf, sizeof(buf), &pos, BB_CAPACITY);
    append_str(buf, sizeof(buf), &pos, "  |  warm: ");
    append_str(buf, sizeof(buf), &pos, g_prev_valid ? "yes" : "no");
    append_str(buf, sizeof(buf), &pos, "\n");
    vp_write(VP_SHELL, buf, COLOR_WHITE);

    if (g_prev_valid && g_prev_panic_seen) {
        pos = 0;
        buf[0] = '\0';
        append_str(buf, sizeof(buf), &pos, "  prev    : PANIC vec=0x");
        append_hex32(buf, sizeof(buf), &pos, g_prev_panic_vec);
        append_str(buf, sizeof(buf), &pos, " rip=0x");
        append_hex64(buf, sizeof(buf), &pos, g_prev_panic_rip);
        if (g_prev_panic_cr2 != 0) {
            append_str(buf, sizeof(buf), &pos, " cr2=0x");
            append_hex64(buf, sizeof(buf), &pos, g_prev_panic_cr2);
        }
        append_str(buf, sizeof(buf), &pos, "\n");
        vp_write(VP_SHELL, buf, COLOR_RED);
    } else {
        vp_write(VP_SHELL, "  prev    : no panic marker from previous boot\n", COLOR_GRAY);
    }
}

void blackbox_dump_console(uint32_t max_entries) {
    if (!g_bb || g_bb->count == 0) {
        vp_write(VP_SHELL, "Blackbox is empty (no events recorded).\n", COLOR_WHITE);
        return;
    }

    uint32_t total = g_bb->count;
    uint32_t show = (max_entries == 0 || max_entries > total) ? total : max_entries;
    uint32_t start = (g_bb->write_idx + BB_CAPACITY - total) % BB_CAPACITY;
    uint32_t skip = total - show;

    char line[VP_LINE_LEN];
    for (uint32_t i = skip; i < total; i++) {
        const bb_entry_t *e = &g_bb->entries[(start + i) % BB_CAPACITY];
        bb_format_entry(line, sizeof(line), e);
        vp_write(VP_SHELL, line, (e->kind == BB_EV_PANIC) ? COLOR_RED : COLOR_WHITE);
    }
    if (max_entries == 0) {
        vp_switch(VP_BOX);
    }
}
