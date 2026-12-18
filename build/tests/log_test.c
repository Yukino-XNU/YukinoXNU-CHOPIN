#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <lk/log.h>
#include <lk/pstore.h>

static unsigned int console_calls;
static char captured[LK_LOG_CAPACITY + 64];
static unsigned int captured_size;

static void sink(const char *text, void *context)
{
    assert(context == captured);
    size_t size = strlen(text);
    assert(captured_size + size < sizeof(captured));
    memcpy(captured + captured_size, text, size + 1);
    captured_size += size;
}

static void persistent_tests(void)
{
    struct { lk_u32 before; lk_u32 words[19]; lk_u32 after; } zone;
    memset(&zone, 0xa5, sizeof(zone));
    zone.words[0] = 0x43474244;
    zone.words[1] = zone.words[2] = 0;
    lk_log_init();
    lk_log_write("entered\n");
    assert(!lk_log_persist_attach(zone.words, sizeof(zone.words)));
    assert(zone.words[0] == 0x43474244 && zone.words[1] == 8 && zone.words[2] == 8);
    assert(!memcmp((unsigned char *)zone.words + 12, "entered\n", 8));
#ifdef LK_DEBUG
    assert(!lk_pstore_console_check(lk_log_record.text, lk_log_record.length));
    ((unsigned char *)zone.words)[12] ^= 1;
    assert(lk_pstore_console_check(lk_log_record.text, lk_log_record.length) == -2);
    ((unsigned char *)zone.words)[12] ^= 1;
    assert(lk_pstore_console_check(lk_log_record.text, lk_log_record.length + 1) == -1);
#endif
    lk_log_write("exception="); lk_log_hex(0x1234);
    assert(zone.words[2] == 36);
    assert(!memcmp((unsigned char *)zone.words + 12,
                   "entered\nexception=0x0000000000001234", 36));
    char text[100]; memset(text, 'z', sizeof(text) - 1); text[99] = 0;
    lk_log_write(text);
    assert(zone.words[1] == 0 && zone.words[2] == 64);
    assert(zone.before == 0xa5a5a5a5 && zone.after == 0xa5a5a5a5);
    unsigned char saved[sizeof(zone)]; memcpy(saved, &zone, sizeof(zone));
    lk_log_init(); lk_log_write("detached");
    assert(!memcmp(saved, &zone, sizeof(zone)));
    assert(!lk_log_persist_attach(zone.words, sizeof(zone.words)));
    assert(zone.words[1] == 8 && zone.words[2] == 8); /* reset and replay */
    assert(!lk_log_persist_attach(NULL, 0));
    memcpy(saved, &zone, sizeof(zone)); lk_log_write("still detached");
    assert(!memcmp(saved, &zone, sizeof(zone)));
    for (unsigned int invalid = 0; invalid < 4; ++invalid) {
        zone.words[0] = invalid == 0 ? 0 : 0x43474244;
        zone.words[1] = invalid == 1 ? 65 : invalid == 2 ? 9 : 0;
        zone.words[2] = invalid == 3 ? 65 : 8;
        memcpy(saved, &zone, sizeof(zone));
        assert(lk_log_persist_attach(zone.words, sizeof(zone.words)) < 0);
        assert(lk_pstore_console_prepare_empty(zone.words, sizeof(zone.words)) < 0);
        lk_log_write("must not modify invalid zone");
        assert(!memcmp(saved, &zone, sizeof(zone)));
    }
    assert(lk_log_persist_attach(zone.words, 12) < 0);
    assert(lk_log_persist_attach((unsigned char *)zone.words + 1, 64) < 0);
    assert(lk_log_persist_attach(zone.words, 1024U * 1024U + 1) < 0);
    /* A verified fresh zone can have a zero header after reset. Only the
     * explicit initializer may accept it; unused bytes/canaries stay intact.
     */
    zone.words[0] = zone.words[1] = zone.words[2] = 0;
    memcpy(saved, &zone, sizeof(zone));
    struct lk_pstore_header header;
    assert(!lk_pstore_console_read_header(zone.words, sizeof(zone.words), &header));
    assert(!header.signature && !header.start && !header.size && !memcmp(saved, &zone, sizeof(zone)));
    assert(lk_log_persist_attach(zone.words, sizeof(zone.words)) < 0);
    assert(!lk_pstore_console_prepare_empty(zone.words, sizeof(zone.words)));
    assert(zone.words[0] == 0x43474244 && !zone.words[1] && !zone.words[2]);
    assert(!memcmp(saved + 16, (unsigned char *)&zone + 16, sizeof(zone) - 16));
    assert(zone.before == 0xa5a5a5a5 && zone.after == 0xa5a5a5a5);
    lk_log_init(); lk_log_write("fresh\n");
    assert(!lk_log_persist_attach(zone.words, sizeof(zone.words)));
    assert(!memcmp((unsigned char *)zone.words + 12, "fresh\n", 6));
    assert(lk_pstore_console_prepare_empty(zone.words, sizeof(zone.words)) < 0);
    assert(lk_pstore_console_prepare_empty(NULL, 0) < 0);
    assert(lk_pstore_console_prepare_empty((unsigned char *)zone.words + 1, 64) < 0);
    assert(lk_pstore_console_read_header(zone.words, 12, &header) < 0);
    lk_log_init();
}

#ifdef LK_DEBUG
static void snapshot_tests(void)
{
    static lk_u32 zone[1024];
    memset(zone, 0, sizeof(zone)); zone[0] = 0x43474244;
    lk_log_init(); lk_log_write("123456789");
    assert(!lk_log_persist_attach(zone, sizeof(zone)));
    lk_u32 calls = console_calls;
    lk_log_debug_snapshot();
    assert(console_calls == calls && lk_log_record.length == 9 && !lk_log_record.dropped);
    const char expected[] = "YXS1 0 00000009 cbf43926\n313233343536373839\nYXE1\n";
    const char *text = (const char *)zone + 12 + 9;
    assert(!memcmp(text, expected, sizeof(expected) - 1));
    lk_u32 frame_size = sizeof(expected) - 1;
    for (lk_u32 i = 0; i < 5; ++i) {
        assert(!memcmp(text + frame_size * i, "YXS1 ", 5));
        assert(text[frame_size * i + 5] == (char)('0' + i));
    }
    assert(zone[2] == 9 + frame_size * 5);
    lk_log_init(); lk_debug_event("fixture", 0x1234);
    assert(!memcmp((const void *)lk_log_record.text,
                   "YukinoXNU: debug fixture=0x0000000000001234\n", lk_log_record.length));
    lk_log_init(); captured_size = 0;
    lk_log_write("YukinoXNU Booted\n"); lk_debug_event("first", 1);
    lk_log_write("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdefghij\n");
    lk_debug_event("last", 2); lk_log_write("console attached\n");
    assert(!lk_log_attach(sink, captured));
    assert(!strcmp(captured, "YukinoXNU Booted\n"
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789abcdefghij\nconsole attached\n"));
    assert(lk_log_record.length > captured_size); /* Diagnostics retained, no screen flood. */
    lk_log_init(); captured_size = 0;
    volatile lk_u32 mmio[3]={0x12345678,0x87654321,0xabcdef01};
    assert(lk_debug_mmio32(mmio+1)==0x87654321);
    assert(mmio[0]==0x12345678 && mmio[1]==0x87654321 && mmio[2]==0xabcdef01);
    assert(!memcmp((const void *)lk_log_record.text,"YukinoXNU: debug mmio 0x",23));
    assert(!lk_log_attach(sink,captured) && !captured_size); /* Trace stays off screen. */
    lk_log_init();
}
#endif

void lk_platform_puts(const char *text)
{
    assert(lk_log_record.length == strlen(text));
    ++console_calls;
}

int main(void)
{
    lk_log_write("before init");
    assert(!lk_log_record.magic && !lk_log_record.length);
    assert(lk_log_attach(sink, captured) < 0);
    lk_log_init();
    assert(lk_log_record.magic == LK_LOG_MAGIC && lk_log_record.header_size == 32);
    lk_puts("first\n");
    assert(console_calls == 1);
    assert(!memcmp((const void *)lk_log_record.text, "first\n", 6));
    lk_log_hex(0x1234);
    assert(!memcmp((const void *)(lk_log_record.text + 6), "0x0000000000001234", 18));
    assert(!lk_log_attach(sink, captured));
    assert(captured_size == 24 && !strcmp(captured, "first\n0x0000000000001234"));
    assert(console_calls == 1 && lk_log_record.length == 24);
    assert(!lk_log_attach(NULL, NULL));
    char text[LK_LOG_CAPACITY + 8];
    memset(text, 'x', sizeof(text) - 1);
    text[sizeof(text) - 1] = 0;
    lk_log_write(text);
    assert(lk_log_record.length == LK_LOG_CAPACITY);
    assert(lk_log_record.dropped == 31);
    captured_size = 0;
    assert(!lk_log_attach(sink, captured));
    assert(captured_size == LK_LOG_CAPACITY);
    lk_log_record.dropped = ~(lk_u64)0;
    lk_log_write("x");
    assert(lk_log_record.dropped == ~(lk_u64)0);
    lk_log_record.dropped = ~(lk_u64)0 - 2;
    lk_log_write("four");
    assert(lk_log_record.dropped == ~(lk_u64)0);
    lk_log_init();
    memset(text, 'x', LK_LOG_CAPACITY - 1); text[LK_LOG_CAPACITY - 1] = 0;
    lk_log_write(text); lk_log_write("ab");
    assert(lk_log_record.length == LK_LOG_CAPACITY && lk_log_record.dropped == 1);
    assert(lk_log_record.text[LK_LOG_CAPACITY - 1] == 'a');
    lk_log_init();
    assert(!lk_log_record.length && !lk_log_record.dropped);
    lk_log_write(NULL);
    lk_puts(NULL);
    assert(!lk_log_record.length && console_calls == 1);
    captured_size = 0;
    assert(!lk_log_attach(sink, captured));
    lk_puts("new\n");
    assert(captured_size == 4 && !strcmp(captured, "new\n"));
    lk_log_init();
    lk_puts("reset\n");
    assert(captured_size == 4); /* init detaches the previous backend */
    persistent_tests();
#ifdef LK_DEBUG
    snapshot_tests();
#endif
    const lk_u64 numbers[]={0,1,10,16384,~(lk_u64)0};
    const char *decimal[]={"0","1","10","16384","18446744073709551615"};
    for (unsigned int i=0;i<sizeof(numbers)/sizeof(numbers[0]);++i) {
        lk_log_init(); lk_log_dec(numbers[i]);
        assert(lk_log_record.length==strlen(decimal[i]) && !memcmp((const void *)lk_log_record.text,decimal[i],strlen(decimal[i])));
        lk_log_init(); captured_size=0;
        assert(!lk_log_attach(sink,captured));
        lk_putdec(numbers[i]); assert(!strcmp(captured,decimal[i]));
    }
    lk_log_init();
    puts("RAM log: console ordering, hex/decimal, capacity, overflow and reset passed");
    return 0;
}
