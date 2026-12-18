/* Host regression for the MT6893 dual-pipeline display handoff resolver.
 * Register values mirror the stock-LK log: two 540x2400 windows, pitch 4352,
 * OVL fmt 0x01002002 (eBGRA8888), right source address offset by 540*4. */
#include <platform/display.h>
#include <stdio.h>
#include <string.h>

static unsigned long passes, failures;
static void verdict(const char *name, int ok)
{
    if (ok) { ++passes; printf("PASS  %s\n", name); }
    else { ++failures; printf("FAIL  %s\n", name); }
}

#define OVL_A 0x14100000ULL
#define OVL_B 0x14001000ULL
#define OVL_C 0x14000000ULL
#define OVL_D 0x14101000ULL
#define DSI 0x1400e000ULL
#define RES_BASE 0x77a20000ULL
#define RES_SIZE 0x27e0000ULL
#define CON 0x01002002u
#define LEFT_BASE (RES_BASE + 0x13ec000ULL)      /* 0x78E0C000 per stock LK */

struct block {
    lk_u64 base;
    lk_u32 src_con, roi, con, size, pitch, addr;
};

struct sim {
    struct block *blocks;
    unsigned count;
    lk_u32 dsi_con, dsi_mode;
};

static lk_u32 sim_read(void *context, lk_u64 address)
{
    struct sim *s = context;
    if (address >= DSI && address < DSI + 0x1000) {
        lk_u32 off = (lk_u32)(address - DSI);
        if (off == MT6893_DSI_CON_CTRL) return s->dsi_con;
        if (off == MT6893_DSI_MODE_CTRL) return s->dsi_mode;
        return 0;
    }
    for (unsigned i = 0; i < s->count; ++i) {
        struct block *b = &s->blocks[i];
        if (!b->base || address < b->base || address >= b->base + 0x1000) continue;
        lk_u32 off = (lk_u32)(address - b->base);
        if (off == MT6893_OVL_SRC_CON) return b->src_con;
        if (off == MT6893_OVL_ROI_SIZE) return b->roi;
        for (lk_u32 n = 0; n < 4; ++n) {
            if (off == MT6893_OVL_LAYER_CON(n)) return b->con;
            if (off == MT6893_OVL_LAYER_SRC_SIZE(n)) return b->size;
            if (off == MT6893_OVL_LAYER_PITCH(n)) return b->pitch;
            if (off == MT6893_OVL_LAYER_ADDR(n)) return b->addr;
        }
        return 0;
    }
    /* Unused OVL instances read as zero; only none of the known blocks means
     * the window does not exist. */
    if ((address >= OVL_A && address < OVL_A + 0x1000) ||
        (address >= OVL_B && address < OVL_B + 0x1000) ||
        (address >= OVL_C && address < OVL_C + 0x1000) ||
        (address >= OVL_D && address < OVL_D + 0x1000))
        return 0;
    return 0xFFFFFFFFu;
}

static struct block blocks[4];
static struct sim sim;
static struct mt6893_display_io io;
static const lk_u64 bases[] = {OVL_A, OVL_B, OVL_C, OVL_D};
static struct lk_memory_range reservation = {RES_BASE, RES_SIZE};
static struct mt6893_display_state state;

static void setup_dual(void)
{
    memset(blocks, 0, sizeof(blocks));
    blocks[0] = (struct block){OVL_A, 1, (2400u << 16) | 1080u, CON,
                               (2400u << 16) | 540u, 4352, (lk_u32)LEFT_BASE};
    blocks[1] = (struct block){OVL_B, 1, (2400u << 16) | 1080u, CON,
                               (2400u << 16) | 540u, 4352, (lk_u32)(LEFT_BASE + 540 * 4)};
    sim.blocks = blocks;
    sim.count = 2;
    sim.dsi_con = MT6893_DSI_EN;
    sim.dsi_mode = MT6893_DSI_MODE_SYNC_PULSE;
    io.context = &sim;
    io.read32 = sim_read;
}

int main(void)
{
    setup_dual();
    int rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("dual pipeline accepted", rc == 0);
    verdict("two windows reported", state.windows == 2);
    verdict("joined canvas width 1080", state.candidate.width == 1080);
    verdict("joined canvas height 2400", state.candidate.height == 2400);
    verdict("canvas stride equals stock pitch 4352", state.candidate.stride == 4352);
    verdict("eBGRA8888 maps to BGRA8888 enum", state.candidate.format == LK_PIXEL_BGRA8888);
    verdict("canvas base is the left window", state.candidate.base == LEFT_BASE);
    verdict("left window width 540", state.window[0].width == 540);
    verdict("right window is offset by 540 pixels",
            state.window[1].base == state.window[0].base + 540 * 4);

    setup_dual();
    blocks[1].addr = (lk_u32)(LEFT_BASE + 2000);
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("mis-offset right window refused", rc < 0);

    setup_dual();
    blocks[1].pitch = 4320;
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("mismatched pitch refused", rc < 0);

    setup_dual();
    blocks[0].con = blocks[1].con = 0;   /* RGB565 code is SoC-dependent */
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("ambiguous format refused", rc < 0);

    setup_dual();
    sim.dsi_con = 0;
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("DSI disabled refused", rc == MT6893_DISPLAY_DSI_OFF);

    setup_dual();
    blocks[0].roi = (2400u << 16) | 1080u;
    blocks[1].roi = (2400u << 16) | 1000u;
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("inconsistent ROI refused", rc < 0);

    setup_dual();
    blocks[0].addr = (lk_u32)(RES_BASE + RES_SIZE - 0x100);
    blocks[1].addr = blocks[0].addr + 540 * 4;
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("out-of-reservation window refused", rc < 0);

    /* Single full-screen layer is still accepted by the handoff path. */
    memset(blocks, 0, sizeof(blocks));
    blocks[0] = (struct block){OVL_A, 1, (2400u << 16) | 1080u, CON,
                               (2400u << 16) | 1080u, 4352, (lk_u32)LEFT_BASE};
    sim.blocks = blocks;
    sim.count = 1;
    sim.dsi_con = MT6893_DSI_EN;
    rc = mt6893_display_handoff(&io, bases, 4, DSI, &reservation, &state);
    verdict("single full-screen layer accepted", rc == 0 && state.windows == 1 &&
            state.candidate.width == 1080);

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
