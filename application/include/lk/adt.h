#pragma once
#include <lk/types.h>

/* Apple's little-endian flattened tree, NOT an Android/Linux FDT. */
#define LK_ADT_MAX_SIZE 32768U
#define LK_ADT_MAX_DEPTH 16U
#define LK_ADT_MAX_PROPERTIES 128U
struct lk_adt_writer {
    unsigned char *data;
    lk_u32 capacity, used, depth, roots;
    lk_u32 nodes[LK_ADT_MAX_DEPTH];
    int failed;
};
int lk_adt_init(struct lk_adt_writer *writer, void *buffer, lk_u32 capacity);
int lk_adt_begin(struct lk_adt_writer *writer, const char *name);
int lk_adt_property(struct lk_adt_writer *writer, const char *key, const void *value, lk_u32 size);
int lk_adt_string(struct lk_adt_writer *writer, const char *key, const char *value);
int lk_adt_u64_pair(struct lk_adt_writer *writer, const char *key, lk_u64 first, lk_u64 second);
int lk_adt_end(struct lk_adt_writer *writer);
/* Zero size on failure; a writer failure poisons the whole tree. */
int lk_adt_finish(struct lk_adt_writer *writer, lk_u32 *size);
int lk_adt_validate(const void *data, lk_u32 size);
/* Full-tree validation precedes lookup. Caller keeps the blob immutable.
 * Absolute paths, '/' for root. -2 absent, -1 malformed. */
int lk_adt_lookup(const void *data, lk_u32 size, const char *path, const char *property,
                  const void **value, lk_u32 *value_size);
