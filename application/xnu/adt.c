#include <lk/adt.h>
#include <lk/endian.h>
#include <lk/memory.h>

static void put32(unsigned char *p, lk_u32 value)
{
    for (lk_u32 i = 0; i < 4; ++i) p[i] = (unsigned char)(value >> (8 * i));
}
static lk_u32 length(const char *text, lk_u32 maximum)
{
    if (!text) return maximum;
    lk_u32 i = 0;
    while (i < maximum && text[i]) ++i;
    return i;
}
static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
static int fail(struct lk_adt_writer *w) { if (w) w->failed = 1; return -1; }

int lk_adt_init(struct lk_adt_writer *w, void *buffer, lk_u32 capacity)
{
    if (!w) return -1;
    *w = (struct lk_adt_writer){.data = buffer, .capacity = capacity};
    if (!buffer || capacity < 8 || capacity > LK_ADT_MAX_SIZE) return fail(w);
    return 0;
}

int lk_adt_property(struct lk_adt_writer *w, const char *key, const void *value, lk_u32 size)
{
    lk_u32 key_size = length(key, 32);
    if (!w || w->failed || !w->depth || w->depth > LK_ADT_MAX_DEPTH || !key_size || key_size == 32 ||
        (size && !value) || size > LK_ADT_MAX_SIZE || w->used > w->capacity) return fail(w);
    lk_u32 node = w->nodes[w->depth - 1], padded = (size + 3) & ~3U;
    lk_u32 count = lk_read_le32(w->data + node);
    if (lk_read_le32(w->data + node + 4) || count == LK_ADT_MAX_PROPERTIES ||
        36 + padded > w->capacity - w->used) return fail(w);
    /* Duplicate names would make Apple's first-match lookup ambiguous. */
    lk_u32 at = node + 8;
    for (lk_u32 i = 0; i < count; ++i) {
        if (equal(key, (const char *)w->data + at)) return fail(w);
        at += 36 + ((lk_read_le32(w->data + at + 32) + 3) & ~3U);
    }
    unsigned char *p = w->data + w->used;
    memset(p, 0, 36 + padded); memcpy(p, key, key_size); put32(p + 32, size);
    if (size) memcpy(p + 36, value, size);
    w->used += 36 + padded;
    put32(w->data + node, count + 1);
    return 0;
}

int lk_adt_string(struct lk_adt_writer *w, const char *key, const char *value)
{
    lk_u32 size = length(value, LK_ADT_MAX_SIZE);
    if (size == LK_ADT_MAX_SIZE) return fail(w);
    return lk_adt_property(w, key, value, size + 1);
}

int lk_adt_u64_pair(struct lk_adt_writer *w, const char *key, lk_u64 a, lk_u64 b)
{
    unsigned char value[16];
    put32(value, (lk_u32)a); put32(value + 4, (lk_u32)(a >> 32));
    put32(value + 8, (lk_u32)b); put32(value + 12, (lk_u32)(b >> 32));
    return lk_adt_property(w, key, value, sizeof(value));
}

int lk_adt_begin(struct lk_adt_writer *w, const char *name)
{
    lk_u32 name_size = length(name, 64);
    if (!w || w->failed || w->depth == LK_ADT_MAX_DEPTH || !name_size || name_size == 64 ||
        (!w->depth && w->roots) || w->used > w->capacity || w->capacity - w->used < 8)
        return fail(w);
    for (lk_u32 i = 0; i < name_size; ++i)
        if ((unsigned char)name[i] < 33 || (unsigned char)name[i] > 126 || name[i] == '/') return fail(w);
    if (w->depth) {
        unsigned char *parent = w->data + w->nodes[w->depth - 1];
        put32(parent + 4, lk_read_le32(parent + 4) + 1);
    } else ++w->roots;
    w->nodes[w->depth++] = w->used;
    memset(w->data + w->used, 0, 8); w->used += 8;
    return lk_adt_string(w, "name", name);
}

int lk_adt_end(struct lk_adt_writer *w)
{
    if (!w || w->failed || !w->depth) return fail(w);
    --w->depth;
    return 0;
}

/* Bounded recursion: <=16 frames. At least 48 bytes per named node ensures
 * total work remains bounded even with attacker-supplied child counts. */
struct scan { const unsigned char *data; lk_u32 size, at; };
static int node(struct scan *s, lk_u32 depth)
{
    if (depth == LK_ADT_MAX_DEPTH || s->at > s->size || s->size - s->at < 8) return -1;
    lk_u32 count = lk_read_le32(s->data + s->at), children = lk_read_le32(s->data + s->at + 4);
    if (!count || count > LK_ADT_MAX_PROPERTIES || children > s->size / 48) return -1;
    lk_u32 first = s->at + 8; s->at = first;
    int name_seen = 0;
    for (lk_u32 i = 0; i < count; ++i) {
        lk_u32 at = s->at;
        if (at > s->size || s->size - at < 36) return -1;
        const char *key = (const char *)s->data + at;
        lk_u32 n = length(key, 32), size = lk_read_le32(s->data + at + 32);
        if (!n || n == 32 || size > s->size - at - 36) return -1;
        lk_u32 padded = (size + 3) & ~3U;
        if (padded > s->size - at - 36) return -1;
        for (lk_u32 previous = first; previous < at;) {
            if (equal(key, (const char *)s->data + previous)) return -1;
            previous += 36 + ((lk_read_le32(s->data + previous + 32) + 3) & ~3U);
        }
        if (equal(key, "name")) {
            const char *value = (const char *)s->data + at + 36;
            if (!size || size > 64 || length(value, size) != size - 1 || size == 1) return -1;
            for (lk_u32 j = 0; j + 1 < size; ++j)
                if ((unsigned char)value[j] < 33 || (unsigned char)value[j] > 126 || value[j] == '/') return -1;
            name_seen = 1;
        }
        s->at += 36 + padded;
    }
    if (!name_seen) return -1;
    for (lk_u32 i = 0; i < children; ++i) if (node(s, depth + 1)) return -1;
    return 0;
}

int lk_adt_validate(const void *data, lk_u32 size)
{
    if (!data || !size || size > LK_ADT_MAX_SIZE || (size & 3)) return -1;
    struct scan s = {.data = data, .size = size};
    return node(&s, 0) || s.at != size ? -1 : 0;
}

int lk_adt_finish(struct lk_adt_writer *w, lk_u32 *size)
{
    if (!size) return fail(w);
    *size = 0;
    if (!w || w->failed || w->depth || w->roots != 1 || lk_adt_validate(w->data, w->used)) return fail(w);
    *size = w->used;
    return 0;
}

static void skip(struct scan *s)
{
    lk_u32 count = lk_read_le32(s->data + s->at), children = lk_read_le32(s->data + s->at + 4);
    s->at += 8;
    for (lk_u32 i = 0; i < count; ++i) s->at += 36 + ((lk_read_le32(s->data + s->at + 32) + 3) & ~3U);
    for (lk_u32 i = 0; i < children; ++i) skip(s);
}
static int lookup(struct scan *s, const char *path, int root, const char *property, const void **value, lk_u32 *size)
{
    lk_u32 count = lk_read_le32(s->data + s->at), children = lk_read_le32(s->data + s->at + 4);
    s->at += 8;
    const char *name = 0;
    const void *found = 0; lk_u32 found_size = 0;
    for (lk_u32 i = 0; i < count; ++i) {
        const char *key = (const char *)s->data + s->at;
        lk_u32 extent = lk_read_le32(s->data + s->at + 32);
        if (equal(key, "name")) name = key + 36;
        if (equal(key, property)) { found = key + 36; found_size = extent; }
        s->at += 36 + ((extent + 3) & ~3U);
    }
    /* NULL path denotes the root, otherwise match exactly one component. */
    if (path && !root) {
        lk_u32 n = 0;
        while (path[n] && path[n] != '/') ++n;
        if (length(name, 64) != n) goto absent;
        for (lk_u32 i = 0; i < n; ++i) if (path[i] != name[i]) goto absent;
        path += n;
        if (*path == '/') ++path;
    }
    if (!path || !*path) {
        if (found) { *value = found; *size = found_size; return 0; }
        goto absent;
    }
    for (lk_u32 i = 0; i < children; ++i) if (!lookup(s, path, 0, property, value, size)) return 0;
    return -2;
absent:
    for (lk_u32 i = 0; i < children; ++i) skip(s);
    return -2;
}

int lk_adt_lookup(const void *data, lk_u32 size, const char *path, const char *property,
                  const void **value, lk_u32 *value_size)
{
    if (!value || !value_size) return -1;
    *value = 0; *value_size = 0;
    if (!path || path[0] != '/' || length(path, 1024) == 1024 || !property ||
        lk_adt_validate(data, size)) return -1;
    for (lk_u32 i = 1; path[i]; ++i) if (path[i] == '/' && (!path[i + 1] || path[i - 1] == '/')) return -1;
    struct scan s = {.data = data, .size = size};
    return lookup(&s, path[1] ? path + 1 : 0, 1, property, value, value_size);
}
