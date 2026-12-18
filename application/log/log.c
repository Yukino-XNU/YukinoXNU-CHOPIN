#include <lk/log.h>
#include <lk/pstore.h>
#include <lk/platform.h>

volatile struct lk_log_record lk_log_record;
static void (*console_sink)(const char *, void *);
static int persist_ready;
static void *console_context;
_Static_assert(__builtin_offsetof(struct lk_log_record, text) == 32, "log wire header");
_Static_assert(sizeof(struct lk_log_record) == 32 + LK_LOG_CAPACITY, "log wire size");

void lk_log_init(void)
{
    lk_log_record.magic = 0;
    console_sink = 0;
    console_context = 0;
    lk_pstore_console_bind(0, 0);
    persist_ready = 0;
    lk_log_record.version = 1;
    lk_log_record.header_size = 32;
    lk_log_record.capacity = LK_LOG_CAPACITY;
    lk_log_record.length = 0;
    lk_log_record.dropped = 0;
    lk_log_record.magic = LK_LOG_MAGIC;
}

void lk_log_write(const char *text)
{
    if (!text || lk_log_record.magic != LK_LOG_MAGIC) return;
    const char *original = text;
    lk_u32 length = lk_log_record.length;
    lk_u64 dropped = lk_log_record.dropped;
    while (*text && length < LK_LOG_CAPACITY)
        lk_log_record.text[length++] = (unsigned char)*text++;
    while (*text++) if (dropped != ~(lk_u64)0) ++dropped;
    /* Single writer, interrupts masked. Commit a complete fragment before
     * touching pstore/MMIO; exception breadcrumbs remain in the RAM prefix.
     */
    __asm__ volatile("" ::: "memory");
    lk_log_record.length = length;
    lk_log_record.dropped = dropped;
    lk_pstore_console_write(original);
}

int lk_log_persist_attach(volatile void *mapping, lk_u32 zone_size)
{
    persist_ready = 0;
    lk_pstore_console_bind(0, 0);
    if (lk_log_record.magic != LK_LOG_MAGIC || lk_log_record.length > LK_LOG_CAPACITY) return -1;
    int status = lk_pstore_console_bind(mapping, zone_size);
    if (status || !mapping) return status;
    persist_ready = 1;
    char chunk[65];
    for (lk_u32 at = 0; at < lk_log_record.length;) {
        lk_u32 count = lk_log_record.length - at;
        if (count > sizeof(chunk) - 1) count = sizeof(chunk) - 1;
        for (lk_u32 i = 0; i < count; ++i) chunk[i] = lk_log_record.text[at + i];
        chunk[count] = 0;
        lk_pstore_console_write(chunk);
        at += count;
    }
    return 0;
}

int lk_log_persist_ready(void)
{
    return persist_ready;
}

static void format_hex(lk_u64 value, char text[19])
{
    const char digits[] = "0123456789abcdef";
    text[0] = '0'; text[1] = 'x';
    for (lk_u32 i = 0; i < 16; ++i) text[2 + i] = digits[(value >> (60 - 4 * i)) & 15];
    text[18] = 0;
}

void lk_log_hex(lk_u64 value)
{
    char text[19];
    format_hex(value, text);
    lk_log_write(text);
}

void lk_puthex(lk_u64 value)
{
    char text[19];
    format_hex(value, text);
    lk_puts(text);
}

static const char *format_dec(lk_u64 value, char text[21])
{
    lk_u32 at = 20;
    text[at] = 0;
    do { text[--at] = '0' + value % 10; value /= 10; } while (value);
    return text + at;
}

void lk_log_dec(lk_u64 value)
{
    char text[21];
    lk_log_write(format_dec(value, text));
}

void lk_putdec(lk_u64 value)
{
    char text[21];
    lk_puts(format_dec(value, text));
}

void lk_puts(const char *text)
{
    if (!text) return;
    lk_log_write(text);
    lk_platform_puts(text);
    if (console_sink) console_sink(text, console_context);
}

int lk_log_attach(void (*sink)(const char *text, void *context), void *context)
{
    console_sink = 0;
    console_context = 0;
    if (!sink) return 0;
    if (lk_log_record.magic != LK_LOG_MAGIC || lk_log_record.length > LK_LOG_CAPACITY) return -1;
    lk_u32 length = lk_log_record.length;
    char chunk[65];
    for (lk_u32 at = 0; at < length;) {
#ifdef LK_DEBUG
        static const char prefix[] = "YukinoXNU: debug ";
        if (!at || lk_log_record.text[at - 1] == '\n') {
            lk_u32 i = 0;
            while (i < sizeof(prefix) - 1 && i < length - at &&
                   lk_log_record.text[at + i] == (unsigned char)prefix[i]) ++i;
            if (i == sizeof(prefix) - 1) {
                while (at < length && lk_log_record.text[at++] != '\n') { }
                continue;
            }
        }
#endif
        lk_u32 count = 0;
        do { chunk[count++] = lk_log_record.text[at++]; }
        while (at < length && count < sizeof(chunk) - 1 && chunk[count - 1] != '\n');
        chunk[count] = 0;
        sink(chunk, context);
    }
    console_context = context;
    console_sink = sink;
    return 0;
}

#ifdef LK_DEBUG
void lk_debug_event(const char *name, lk_u64 value)
{
    lk_log_write("YukinoXNU: debug ");
    lk_log_write(name);
    lk_log_write("=");
    lk_log_hex(value);
    lk_log_write("\n");
}

lk_u32 lk_debug_mmio32(const volatile lk_u32 *address)
{
    lk_log_write("YukinoXNU: debug mmio ");
    lk_log_hex((lk_uptr)address);
    lk_log_write("=");
    lk_u32 value = *address;
    lk_log_hex(value);
    lk_log_write("\n");
    return value;
}
#endif

#ifdef LK_DEBUG
static void hex32(lk_u32 value, char out[8])
{
    static const char digits[] = "0123456789abcdef";
    for (lk_u32 i = 0; i < 8; ++i) out[i] = digits[(value >> (28 - 4 * i)) & 15];
}

void lk_log_debug_snapshot(void)
{
    if (lk_log_record.magic != LK_LOG_MAGIC || lk_log_record.length > LK_LOG_CAPACITY) return;
    lk_u32 length = lk_log_record.length, crc = ~0U;
    for (lk_u32 i = 0; i < length; ++i) {
        crc ^= lk_log_record.text[i];
        for (lk_u32 bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
    }
    crc = ~crc;
    static const char digits[] = "0123456789abcdef";
    for (lk_u32 copy = 0; copy < 5; ++copy) {
        char header[] = "YXS1 0 00000000 00000000\n";
        header[5] = '0' + copy; hex32(length, header + 7); hex32(crc, header + 16);
        lk_pstore_console_write(header);
        for (lk_u32 at = 0; at < length;) {
            char line[66];
            lk_u32 count = length - at;
            if (count > 32) count = 32;
            for (lk_u32 i = 0; i < count; ++i) {
                unsigned char byte = lk_log_record.text[at + i];
                line[i * 2] = digits[byte >> 4]; line[i * 2 + 1] = digits[byte & 15];
            }
            line[count * 2] = '\n'; line[count * 2 + 1] = 0;
            lk_pstore_console_write(line);
            at += count;
        }
        lk_pstore_console_write("YXE1\n");
    }
}
#endif
