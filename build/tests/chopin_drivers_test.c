/* Host regression for the MT6893 diagnostic drivers (UART / TOPRGU / TRNG).
 *
 * The drivers are driven through the injectable mt6893_io interface with a
 * simulated 32-bit register bank, so no real MMIO is ever touched.  The test
 * also pins the "disabled by default" contract: no write may happen when the
 * caller should not be talking to the hardware (timeouts, stuck blocks).
 */
#include <platform/mt6893_io.h>
#include <stdio.h>
#include <string.h>

static unsigned long passes, failures;

static void check(const char *name, int condition, const char *detail)
{
    if (condition) {
        ++passes;
        printf("PASS  %s\n", name);
    } else {
        ++failures;
        printf("FAIL  %s   %s\n", name, detail ? detail : "");
    }
}

#define SIM_BASE 0x1000u

struct sim {
    lk_u32 regs[0x100];   /* byte offset -> 32-bit register */
    lk_u64 base;
    int reads, writes;
    int freeze;           /* ignore writes: models a stuck/absent block */
};

static unsigned sim_index(struct sim *sim, lk_u64 address)
{
    return (unsigned)((address - sim->base) & 0xFF);
}

static lk_u32 sim_read(void *context, lk_u64 address)
{
    struct sim *sim = context;
    ++sim->reads;
    return sim->regs[sim_index(sim, address)];
}

static void sim_write(void *context, lk_u64 address, lk_u32 value)
{
    struct sim *sim = context;
    ++sim->writes;
    if (sim->freeze) return;
    sim->regs[sim_index(sim, address)] = value;
}

static struct mt6893_io io_for(struct sim *sim)
{
    sim->base = SIM_BASE;
    struct mt6893_io io = {.context = sim, .read32 = sim_read, .write32 = sim_write};
    return io;
}

int main(void)
{
    struct sim sim;
    struct mt6893_io io;

    /* ---- UART ---- */
    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    /* The UART registers are 32-bit and spaced by 1 << regshift (downstream:
     * port.iotype = UPIO_MEM32, port.regshift = 2). */
    sim.regs[MT6893_UART_LSR << MT6893_UART_REG_SHIFT] = MT6893_UART_LSR_THRE;
    int status = mt6893_uart_putc(&io, SIM_BASE, 'A', 8);
    check("uart: byte written when THRE is set", status == 0, "returned error");
    check("uart: THR holds the character",
          sim.regs[MT6893_UART_THR << MT6893_UART_REG_SHIFT] == 'A', "wrong THR value");
    check("uart: LSR polled before writing", sim.reads >= 1, "no read");
    check("uart: exactly one write", sim.writes == 1, "unexpected write count");

    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    status = mt6893_uart_putc(&io, SIM_BASE, 'B', 4);
    check("uart: timeout without THRE", status == -1, "did not time out");
    check("uart: no write on timeout", sim.writes == 0, "wrote without THRE");
    check("uart: poll count is bounded", sim.reads == 4, "wrong poll count");
    check("uart: rejects null io", mt6893_uart_putc(0, SIM_BASE, 'x', 1) == -1, "accepted null");

    /* ---- TOPRGU watchdog ---- */
    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    sim.regs[MT6893_WDT_MODE] = MT6893_WDT_MODE_EN;
    lk_u32 before = 0;
    status = mt6893_wdt_disable(&io, SIM_BASE, &before);
    check("wdt: enabled watchdog disabled", status == 0, "returned error");
    check("wdt: previous mode reported", before == MT6893_WDT_MODE_EN, "wrong previous mode");
    check("wdt: two writes (reload + mode)", sim.writes == 2, "unexpected write count");
    check("wdt: enable bit cleared", (sim.regs[MT6893_WDT_MODE] & MT6893_WDT_MODE_EN) == 0,
          "enable bit still set");
    check("wdt: mode key present in the upper bits",
          (sim.regs[MT6893_WDT_MODE] & 0xFF000000u) == (MT6893_WDT_MODE_KEY & 0xFF000000u),
          "key missing");

    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    status = mt6893_wdt_disable(&io, SIM_BASE, 0);
    check("wdt: already-disabled watchdog untouched", status == 0 && sim.writes == 0,
          "wrote to an already disabled watchdog");

    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    sim.regs[MT6893_WDT_MODE] = MT6893_WDT_MODE_EN;
    sim.freeze = 1;
    status = mt6893_wdt_disable(&io, SIM_BASE, 0);
    check("wdt: stuck watchdog reported instead of pretending success", status == -2,
          "reported success");

    /* ---- TRNG ---- */
    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    sim.regs[MT6893_TRNG_CTRL] = MT6893_TRNG_READY;
    sim.regs[MT6893_TRNG_DATA] = 0x5A;
    lk_u32 words[2] = {0, 0};
    status = mt6893_trng_read(&io, SIM_BASE, words, 2, 4);
    check("trng: words read when READY", status == 0 && words[0] == 0x5A, "bad read");
    check("trng: enable written without clearing READY",
          sim.regs[MT6893_TRNG_CTRL] == (MT6893_TRNG_READY | MT6893_TRNG_EN),
          "unexpected control rewrite");

    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    status = mt6893_trng_read(&io, SIM_BASE, words, 1, 3);
    check("trng: READY timeout reported", status == -2, "did not time out");
    check("trng: enables the block when it was off", (sim.regs[MT6893_TRNG_CTRL] & MT6893_TRNG_EN) != 0,
          "never enabled the block");

    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    sim.regs[MT6893_TRNG_CTRL] = MT6893_TRNG_READY;
    sim.regs[MT6893_TRNG_DATA] = 0x00;
    check("trng: all-zero sample refused", mt6893_trng_read(&io, SIM_BASE, words, 2, 2) == -3,
          "accepted all-zero entropy");

    memset(&sim, 0, sizeof(sim));
    io = io_for(&sim);
    sim.regs[MT6893_TRNG_CTRL] = MT6893_TRNG_READY;
    sim.regs[MT6893_TRNG_DATA] = 0xFFFFFFFFu;
    check("trng: all-ones sample refused", mt6893_trng_read(&io, SIM_BASE, words, 2, 2) == -3,
          "accepted all-ones entropy");
    check("trng: rejects null output", mt6893_trng_read(&io, SIM_BASE, 0, 1, 1) == -1, "accepted null");

    printf("\nSUMMARY pass=%lu fail=%lu\n", passes, failures);
    return failures ? 1 : 0;
}
