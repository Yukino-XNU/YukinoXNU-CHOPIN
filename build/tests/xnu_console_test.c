/* Run the XNU hardware bridge and MT6985 backend over the existing canaried,
 * dual-pipe command-panel fixture. Only XNU DT and virtual-map APIs are stubbed.
 * Physical bank addresses are never dereferenced by this host executable. */
#define main display_regressions
#include "display_test.c"
#undef main
#include <lk/xnu_console.h>
#include <pexpert/device_tree.h>
#include <stdint.h>
#include <sys/wait.h>
#include <unistd.h>

static struct lk_framebuffer fb;
static struct lk_memory_range regs[7];
static unsigned char *pixel_mapping;
static int present_node = 1, scenario, maps;
void yukino_trace_stage(unsigned stage) { (void)stage; }
void yukino_trace_values(unsigned stage, lk_u64 a, lk_u64 b, lk_u64 c)
{ (void)stage; (void)a; (void)b; (void)c; }
int yukino_trace_active(void) { return 1; }

int SecureDTLookupEntry(DTEntry parent, const char *name, DTEntry *node)
{
    (void)parent;
    if (!present_node || strcmp(name, "/yukino-framebuffer")) return -1;
    *node = &fb;
    return kSuccess;
}

int SecureDTGetProperty(DTEntry node, const char *name, const void **value, unsigned *size)
{
    assert(node == &fb);
    static const char compatible[] = "mediatek,mt6985-inherited-display";
    const char *names[] = {"width", "height", "stride", "format"};
    const lk_u32 *fields[] = {&fb.width, &fb.height, &fb.stride, (const lk_u32 *)&fb.format};
    if (!strcmp(name, "reg")) { *value = &fb.base; *size = scenario == 1 ? 8 : 16; }
    else if (!strcmp(name, "compatible")) { *value = compatible; *size = sizeof(compatible); }
    else if (!strcmp(name, "display-reg")) { *value = regs; *size = sizeof(regs); }
    else {
        for (unsigned i = 0; i < 4; ++i) if (!strcmp(name, names[i])) {
            *value = fields[i]; *size = 4; return kSuccess;
        }
        return -1;
    }
    return kSuccess;
}

static void *map(lk_u64 base, lk_u64 size, int framebuffer_memory)
{
    ++maps;
    if (scenario == 3 && maps == 4) return NULL;
    if (framebuffer_memory) {
        assert(!"XNU vc owns framebuffer mapping; the bridge only maps MMIO");
        return NULL;
    }
    for (unsigned i = 0; i < 7; ++i) if (base == regs[i].base && size == regs[i].size)
        return words[i] + 1;
    assert(!"mapping outside validated resources");
    return NULL;
}
uintptr_t ml_io_map(uintptr_t base, uintptr_t size) { return (uintptr_t)map(base, size, 0); }
uintptr_t ml_io_map_wcomb(uintptr_t base, uintptr_t size) { return (uintptr_t)map(base, size, 1); }

/* Count completed presents without replacing the real driver submission. */
static void run_case(int mode)
{
    scenario = mode;
    dual_canvas();
    fb = (struct lk_framebuffer){.base = 0xfe612000, .size = 4880ULL * 2712,
        .width = 1220, .height = 2712, .stride = 4880, .format = LK_PIXEL_ARGB8888};
    const lk_u64 bases[] = {0x14402000,0x1400d000,0x14001000,0x14401000,0x14201000,0x14601000,0x14602000};
    for (unsigned i = 0; i < 7; ++i) regs[i] = (struct lk_memory_range){bases[i], 0x1000};
    pixel_mapping = malloc(fb.size);
    assert(pixel_mapping);
    memset(pixel_mapping, 0x5a, fb.size);
    if (mode == 2) regs[6].base += 4;
    if (mode == 7) fb.format = LK_PIXEL_ABGR8888;
    present_node = 0;
    assert(yukino_console_prepare(map) == 0 && !yukino_console_ready());
    present_node = 1;
    memcpy(saved, words, sizeof(words));
    int result = yukino_console_prepare(map);
    assert(!memcmp(saved, words, sizeof(words))); /* No MMIO writes during preparation. */
    for (unsigned i = 0; i < fb.size; ++i) assert(pixel_mapping[i] == 0x5a);
    assert(!yukino_console_ready());
    if ((mode >= 1 && mode <= 3) || mode == 7) { assert(result < 0); goto done; }
    assert(result == 1 && maps == 7);
    if (mode == 6) R(0xf60) += 4; /* Last pixel leaves the exact canvas reservation. */
    if (mode == 4) O(0x2c) = 0; /* Handoff changed: refuse rather than guess. */
    if (mode == 5) completion_irq = 2; /* CMD_DONE without fresh FRAME_DONE. */
    result = yukino_console_activate();
    if (mode == 4 || mode == 6) { assert(result < 0 && !yukino_console_ready()); goto done; }
    assert(result == 1 && yukino_console_ready());
    assert(O(0x50) == 0x20ff && R(0x50) == 0x20ff);
    saved[0][1 + 0x50/4] &= ~0x100U;
    saved[6][1 + 0x50/4] &= ~0x100U;
    assert(!memcmp(saved, words, sizeof(words))); /* Only adopted-plane AEN changed. */
    for (unsigned i = 0; i < fb.size; ++i) assert(pixel_mapping[i] == 0x5a);
    /* An external renderer owns pixels. The bridge must submit them unchanged. */
    pixel_mapping[0] = 0x12;
    int status = yukino_console_present();
    if (mode == 5) { assert(status < 0); goto done; }
    assert(status == 0 && !frame_armed && (D(0xc) & 0x10));
    assert(pixel_mapping[0] == 0x12);
    for (unsigned i = 1; i < fb.size; ++i) assert(pixel_mapping[i] == 0x5a);
    assert(yukino_console_activate() == 1 && maps == 7); /* No reconfiguration. */
    for (unsigned i = 0; i < 7; ++i) assert(words[i][0] == 0x12345678 && words[i][1025] == 0x87654321);
done:
    free(pixel_mapping);
}

int main(void)
{
    for (int mode = 0; mode < 8; ++mode) {
        pid_t child = fork(); assert(child >= 0);
        if (!child) { run_case(mode); exit(0); }
        int status; assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    }
    puts("XNU hardware bridge: no pixel rendering, dual-pipe submit and refusal cases passed");
    return 0;
}
