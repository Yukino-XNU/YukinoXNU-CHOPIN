#pragma once

/* Setup runs with IRQs masked in PE_init_cpu. The optional selftest runs
 * in the bootstrap thread with the scheduler and timer interrupts enabled. */
void yukino_gic_init(void);
void yukino_gic_selftest(void);
void yukino_send_self_ipi(void);

void yukino_send_ipi(unsigned long long affinity);
int yukino_gic_mask_spi(unsigned);
typedef void (*yukino_spi_handler_t)(unsigned intid, void *ctx);
int yukino_gic_register_spi(unsigned intid, yukino_spi_handler_t handler, void *ctx);
int yukino_gic_enable_spi(unsigned intid, int level_high);
int yukino_gic_dispatch_spi(unsigned intid);
