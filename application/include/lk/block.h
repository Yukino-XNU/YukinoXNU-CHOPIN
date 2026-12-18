#pragma once
#include <lk/types.h>

enum lk_block_error {
    LK_BLOCK_INVALID = -1, LK_BLOCK_IO = -2, LK_BLOCK_TIMEOUT = -3,
    LK_BLOCK_UNSUPPORTED = -4, LK_BLOCK_BUSY = -5, LK_BLOCK_READ_ONLY = -6,
    LK_BLOCK_NOT_FOUND = -7,
};
struct lk_block {
    void *context;
    lk_u64 count;
    lk_u32 size; /* Device logical block size, not an assumed GPT sector size. */
    int (*read)(void *, lk_u64, lk_u32, void *);
    int (*write)(void *, lk_u64, lk_u32, const void *);
    int (*flush)(void *);
};
/* Scratch must hold one logical block; partial writes are deliberately absent. */
/* Caller serializes read/modify/write and provides separate scratch/input. */
int lk_block_write_bytes(const struct lk_block *,lk_u64,lk_u32,const void *,void *,lk_u32);
int lk_block_read_bytes(const struct lk_block *, lk_u64, lk_u32, void *, void *, lk_u32);
struct lk_gpt_partition { lk_u64 first, count; unsigned char guid[16]; };
struct lk_gpt_check {
    const char *stage;
    int error, table_valid;
    lk_u64 header, signature, current, alternate, first, last, table, entry_first, entry_last;
    lk_u32 revision, header_size, reserved, entries, entry_size, entry_index, crc_expected, crc_actual;
};
struct lk_gpt_report { struct lk_gpt_check primary, backup; int used_backup; };
int lk_gpt_find(const struct lk_block *, const char *, void *, lk_u32, struct lk_gpt_partition *);
int lk_gpt_find_report(const struct lk_block *, const char *, void *, lk_u32,
                       struct lk_gpt_partition *, struct lk_gpt_report *);

/* DMA memory is supplied and owned by the caller, including after a timeout.
 * sync(cpu=0) publishes CPU writes; sync(cpu=1) makes device writes visible. */
struct lk_dma_io {
    void *context;
    lk_u32 (*read32)(void *, lk_u32);
    void (*write32)(void *, lk_u32, lk_u32);
    lk_u64 (*time_us)(void *);
    void (*sync)(void *, lk_u32, lk_u32, int cpu);
    unsigned char *memory;
    lk_u64 physical;
    lk_u32 bytes;
};
