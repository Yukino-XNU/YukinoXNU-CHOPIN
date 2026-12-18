/* Host regression for the MT6893 read-only scanout decoder (simulated registers,
 * no MMIO).  Register values mirror the downstream driver's own pack formats. */
#include <platform/display.h>
#include <stdio.h>
#include <string.h>

/* OVL CON bits (mirror of platform/mediatek/MT6893/display.c) */
#define OVL_CON_BYTE_SWAP (1u << 24)
#define OVL_CON_RGB_SWAP (1u << 25)

static unsigned long passes, failures;

static void verdict(const char *name, int ok, const char *detail)
{
    if (ok) { ++passes; printf("PASS  %s\n", name); }
    else { ++failures; printf("FAIL  %s   %s\n", name, detail ? detail : ""); }
}

#define OVL 0x14000000ULL
#define RDMA 0x14003000ULL
#define DSI 0x1400e000ULL
#define RES_BASE 0x77a20000ULL
#define RES_SIZE 0x27e0000ULL

struct sim {
    lk_u32 dsi_con, dsi_mode;
    lk_u32 ovl_src_con, ovl_roi;
    lk_u32 layer_en_mask;
    lk_u32 layer_con[4], layer_size[4], layer_pitch[4], layer_pitch_msb[4], layer_addr[4];
    lk_u32 rdma_global, rdma_size0, rdma_size1, rdma_addr, rdma_pitch;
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
    if (address >= OVL && address < OVL + 0x1000) {
        lk_u32 off = (lk_u32)(address - OVL);
        if (off == MT6893_OVL_SRC_CON) return s->ovl_src_con;
        if (off == MT6893_OVL_ROI_SIZE) return s->ovl_roi;
        for (lk_u32 n = 0; n < 4; ++n) {
            if (off == MT6893_OVL_LAYER_CON(n)) return s->layer_con[n];
            if (off == MT6893_OVL_LAYER_SRC_SIZE(n)) return s->layer_size[n];
            if (off == MT6893_OVL_LAYER_PITCH(n)) return s->layer_pitch[n];
            if (off == MT6893_OVL_LAYER_PITCH_MSB(n)) return s->layer_pitch_msb[n];
            if (off == MT6893_OVL_LAYER_ADDR(n)) return s->layer_addr[n];
        }
        return 0;
    }
    if (address >= RDMA && address < RDMA + 0x1000) {
        lk_u32 off = (lk_u32)(address - RDMA);
        if (off == MT6893_RDMA_GLOBAL_CON) return s->rdma_global;
        if (off == MT6893_RDMA_SIZE_CON_0) return s->rdma_size0;
        if (off == MT6893_RDMA_SIZE_CON_1) return s->rdma_size1;
        if (off == MT6893_RDMA_MEM_START_ADDR) return s->rdma_addr;
        if (off == MT6893_RDMA_MEM_SRC_PITCH) return s->rdma_pitch;
        return 0;
    }
    return 0xffffffffu;
}

static void setup_valid(struct sim *s, lk_u32 width, lk_u32 height, lk_u32 pitch,
                        lk_u32 addr, lk_u32 con)
{
    memset(s, 0, sizeof(*s));
    s->dsi_con = MT6893_DSI_EN;
    s->dsi_mode = MT6893_DSI_MODE_SYNC_PULSE;      /* DSC video, sync pulse */
    s->ovl_src_con = 1;                            /* layer 0 enabled */
    s->ovl_roi = (height << 16) | width;
    s->layer_con[0] = con;
    s->layer_size[0] = (height << 16) | width;
    s->layer_pitch[0] = pitch & 0xffff;
    s->layer_pitch_msb[0] = (pitch >> 16) & 0xf;
    s->layer_addr[0] = addr;
    s->rdma_global = 0;
}

static int probe(struct sim *s, struct mt6893_display_state *state)
{
    struct mt6893_display_io io = {.context = s, .read32 = sim_read};
    struct lk_memory_range reservation = {RES_BASE, RES_SIZE};
    return mt6893_display_probe(&io, OVL, RDMA, DSI, &reservation, state);
}

int main(void)
{
    struct sim s;
    struct mt6893_display_state st;
    const lk_u32 width = 1080, height = 2400, pitch = 4352;
    const lk_u32 addr = (lk_u32)(RES_BASE + 0x1000);

    setup_valid(&s, width, height, pitch, addr, 3u << 12);   /* ARGB8888 family */
    int status = probe(&s, &st);
    { char d[64]; snprintf(d, sizeof(d), "refused=%d", (int)st.refusal);
      verdict("valid video-mode scanout accepted", status == 0, d); }
    verdict("decoded geometry", status == 0 && st.candidate.width == width &&
            st.candidate.height == height && st.candidate.stride == pitch,
            "wrong geometry");
    verdict("decoded buffer inside the reservation",
            status == 0 && st.candidate.base == addr &&
            st.candidate.size <= RES_SIZE, "wrong base/size");
    verdict("decoded format", status == 0 && st.candidate.format == LK_PIXEL_RGBA8888,
            "wrong format");
    printf("  candidate base=0x%llx size=%llu w=%u h=%u stride=%u format=%d\n",
           (unsigned long long)st.candidate.base, (unsigned long long)st.candidate.size,
           st.candidate.width, st.candidate.height, st.candidate.stride,
           (int)st.candidate.format);

    setup_valid(&s, width, height, pitch, addr, (3u << 12) | OVL_CON_BYTE_SWAP);
    verdict("byte-swapped variant decodes to BGRA",
            probe(&s, &st) == 0 && st.candidate.format == LK_PIXEL_BGRA8888,
            "wrong mapping");

    setup_valid(&s, width, height, pitch, addr, 0);            /* RGB565 code */
    verdict("ambiguous RGB565 code refused", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12) | (1u << 25));
    verdict("RGB_SWAP variant refused", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.dsi_con = 0;
    verdict("DSI disabled refused", probe(&s, &st) < 0 && st.refusal == MT6893_DISPLAY_DSI_OFF,
            "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.dsi_mode = 0;                                    /* command mode */
    verdict("command mode has no derivable format",
            probe(&s, &st) < 0 && st.refusal == MT6893_DISPLAY_NO_SOURCE, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.layer_addr[0] = (lk_u32)(RES_BASE - 0x1000);
    verdict("source outside reservation refused", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.layer_size[0] = (height << 16) | (width - 1);
    s.ovl_roi = (height << 16) | width;
    verdict("partially cropped layer refused", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.ovl_src_con = 0;                                 /* nothing enabled */
    verdict("no enabled layer refused", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.ovl_src_con = 3;                                 /* two full-screen layers */
    memcpy(&s.layer_con[1], &s.layer_con[0], sizeof(s.layer_con[0]));
    s.layer_size[1] = s.layer_size[0];
    s.layer_pitch[1] = s.layer_pitch[0];
    s.layer_addr[1] = addr + pitch * height;
    verdict("two candidate layers refused as ambiguous", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, 64, addr, (3u << 12));      /* pitch < width*4 */
    verdict("undersized pitch refused", probe(&s, &st) < 0, "accepted");

    setup_valid(&s, width, height, pitch, addr, (3u << 12));
    s.layer_addr[0] = (lk_u32)(RES_BASE + RES_SIZE - 0x100);   /* overflows */
    verdict("oversized buffer refused", probe(&s, &st) < 0, "accepted");

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
