#ifndef OPENETD_BLACKBOX_H
#define OPENETD_BLACKBOX_H

#include "types.h"

#define BB_MAGIC    0x42445445u
#define BB_VERSION  2u
#define BB_CAPACITY 256u

typedef enum {
    BB_EV_NONE = 0,
    BB_EV_BOOT,
    BB_EV_IRQ,
    BB_EV_ATA_READ,
    BB_EV_ATA_WRITE,
    BB_EV_FS_MOUNT,
    BB_EV_PANIC,
    BB_EV_REBOOT,
    BB_EV_CLEAR
} bb_event_kind_t;

typedef struct __attribute__((packed)) {
    uint64_t tsc;
    uint32_t seq;
    uint32_t boot_id;
    uint16_t kind;
    uint16_t flags;
    uint64_t arg0;
    uint64_t arg1;
    uint64_t rip;
} bb_entry_t;

typedef struct __attribute__((packed)) {
    uint32_t   magic;
    uint32_t   version;
    uint32_t   checksum;
    uint32_t   boot_id;
    uint32_t   write_idx;
    uint32_t   count;
    uint32_t   seq_next;
    uint32_t   panic_seen;
    uint32_t   last_panic_vec;
    uint32_t   reserved;
    uint64_t   last_panic_rip;
    uint64_t   last_panic_cr2;
    bb_entry_t entries[BB_CAPACITY];
} bb_state_t;

void blackbox_init(void);
void blackbox_sync_disk_panic(void);
void blackbox_log(bb_event_kind_t kind, uint16_t flags, uint64_t arg0, uint64_t arg1, uint64_t rip);
void blackbox_mark_panic(uint32_t vec, uint64_t rip, uint64_t cr2);
int blackbox_had_previous_panic(uint32_t *out_vec, uint64_t *out_rip, uint64_t *out_cr2);
const char *blackbox_recovery_note(void);
const char *blackbox_event_name(uint16_t kind);
uint32_t blackbox_count(void);
uint32_t blackbox_boot_id(void);
uint64_t blackbox_phys_addr(void);
bool blackbox_is_persistent_ram(void);
void blackbox_dump_console(uint32_t max_entries);
void blackbox_print_status(void);
void blackbox_clear(void);

#endif
