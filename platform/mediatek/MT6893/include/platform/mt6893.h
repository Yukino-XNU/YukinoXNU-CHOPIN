#pragma once

/* MT6893 platform-family facts for the chopin handset (Xiaomi Redmi Note 10 Pro
 * 5G).  Every value is taken from the live FDT captured from this device on
 * 2026-11-24 (evidence/chopin-m5-2026-11-24/fdt-headers/live.dtb) or from the
 * runtime observations named on each line.  Nothing is inherited from MT6985.
 *
 * A value appearing here only means "the firmware describes this resource".
 * It does not authorise touching the hardware: early.c enables only the
 * resources that were independently confirmed, and keeps the rest behind
 * explicit evidence gates.
 */

/* Live FDT root: compatible = "mediatek,MT6893" (upper case, unlike the
 * lower-case "mediatek,mt6985" used by the MT6985 reference). */
#define MT6893_FDT_COMPATIBLE "mediatek,MT6893"

/* Live FDT interrupt-controller (arm,gic-v3):
 *   reg = <0x0 0xC000000 0x0 0x40000>, <0x0 0xC040000 0x0 0x200000>
 * /proc/interrupts confirms GICv3 at runtime. */
#define MT6893_GICD_BASE 0x0C000000ULL
#define MT6893_GICD_SIZE 0x00040000ULL
#define MT6893_GICR_BASE 0x0C040000ULL
#define MT6893_GICR_SIZE 0x00200000ULL

/* Live FDT arm,armv8-timer: <0x1 0xd 0x4>, <0x1 0xe 0x4>, <0x1 0xb 0x4>,
 * <0x1 0xa 0x4> => virtual timer PPI 11 => GIC INTID 27. */
#define MT6893_VIRTUAL_TIMER_INTID 27

/* Live FDT serial@11002000 ("mediatek,mt6577-uart", 8250/16550 compatible).
 * /proc/tty/driver/serial: 0: uart:ST16650V2 mmio:0x11002000 irq:318.
 * Presence is evidenced; usability from the LK stage is NOT. */
#define MT6893_UART0_BASE 0x11002000ULL

/* Live FDT ufshci@11270000: compatible "mediatek,ufshci",
 * reg = <0x0 0x11270000 0x0 0x2300>, interrupts = <0x0 0x69 0x4>.
 * Runtime: /sys/bus/platform/devices/11270000.ufshci -> platform/bootdevice. */
#define MT6893_UFS_BASE 0x11270000ULL
#define MT6893_UFS_SIZE 0x00002300ULL

/* Live FDT /chosen: ramoops.mem_address=0x48090000 ramoops.mem_size=0xe0000
 * (console_size=0x40000, pmsg_size=0x10000); /sys/fs/pstore contains
 * console-ramoops.  The region is also reserved as mblock-17-pstore. */
#define MT6893_RAMOOPS_BASE 0x48090000ULL
#define MT6893_RAMOOPS_SIZE 0x000E0000ULL

/* Live FDT reserved-memory mblock-19-framebuffer:
 *   reg = <0x0 0x77A20000 0x0 0x27E0000>, compatible "mediatek,framebuffer".
 * Separately, /chosen/atag,videolfb-fb_base_l = 0x7E020000 and vramSize =
 * 0x1BE0000 describe the bootloader's own scanout buffer.  The two are not the
 * same range, the panel is reported with islcm_inited=0 and the running DRM
 * connector says dpms=Off, so neither range may be assumed to be displayable
 * without the panel power-on sequence. */
#define MT6893_FRAMEBUFFER_RESERVED_BASE 0x77A20000ULL
#define MT6893_FRAMEBUFFER_RESERVED_SIZE 0x027E0000ULL
#define MT6893_VIDEOLFB_TAG_BASE 0x7E020000ULL
#define MT6893_VIDEOLFB_TAG_SIZE 0x01BE0000ULL

/* Live FDT memory node: reg = <0x0 0x40000000 0x2 0x0> => 8 GiB at 1 GiB.
 * /proc/meminfo MemTotal is 7,683,380 kB once firmware carveouts are removed. */
#define MT6893_DRAM_BASE 0x40000000ULL
#define MT6893_DRAM_SIZE 0x200000000ULL
