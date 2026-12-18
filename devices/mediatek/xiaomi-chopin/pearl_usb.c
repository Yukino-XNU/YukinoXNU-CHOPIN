/*
 * Chopin (MT6893) minimal pure USB CDC-ACM serial console.
 *
 * Streams the kernel console ring (pearl_usb_console_write()) over MTU3 EP0/EP1/EP2/EP3
 * in CDC-ACM mode without Apple Mux, Lockdown, AFC, VFS shell/logging, raw storage,
 * battery, or KDP bloat.
 */

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/errno.h>
#include <sys/types.h>
#include <sys/conf.h>
#include <sys/uio.h>
#include <sys/proc.h>
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <kern/debug.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <mach/mach_time.h>
#include <vm/vm_kern.h>
#include <vm/pmap.h>
#include <machine/machine_routines.h>
#include <arm/caches_internal.h>
#include <arm/memory_types.h>
#include <lk/xnu_irq.h>
#include <lk/xnu_wifi.h>
#include <pexpert/pexpert.h>

extern const char *chopin_desktop_log(void);
extern void chopin_print_diag_summary(void);

#pragma clang attribute push(__attribute__((minsize)), apply_to = function)

extern vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
extern void thread_terminate_self(void);
extern ppnum_t pmap_find_phys(pmap_t, addr64_t);

/* Dynamically allocated 64 KiB console ring keeps __DATA.__bss minimal. */
#define USB_CONSOLE_RING_SIZE   (64U << 10)
#define USB_EP0_DIAG_LIMIT      16U
#define USB_EP0_ACTIVE_POLL_US  125U
#define USB_EP0_IDLE_POLL_US    15000U

static char *usb_console_ring;
static uint64_t usb_console_total;
static uint64_t usb_console_committed;
static volatile int usb_console_armed;

void
pearl_usb_console_write(const char *c, int size)
{
	/* Plain load check before any LSE/exclusive atomic so pre-MMU/pre-probe callers never trap. */
	if (!usb_console_armed || !usb_console_ring || !c || size <= 0)
		return;
	__asm__ volatile("dmb ishld" ::: "memory");
	uint64_t at = __atomic_fetch_add(&usb_console_total, (uint64_t)size,
	    __ATOMIC_RELAXED);
	for (int i = 0; i < size; i++)
		usb_console_ring[(at + (uint64_t)i) % USB_CONSOLE_RING_SIZE] = c[i];
	__atomic_store_n(&usb_console_committed, at + (uint64_t)size,
	    __ATOMIC_RELEASE);
}

/* Phase M3: 256 KiB USB Bulk-OUT RX ring + /dev/yukino_usb cdev */
#define USB_RX_RING_SIZE        (256U << 10)
#define USB_RX_RING_MASK        (USB_RX_RING_SIZE - 1U)

static uint8_t *usb_rx_ring;
static uint32_t usb_rx_head;
static uint32_t usb_rx_tail;
static int usb_cdev_registered;

static void
usb_rx_ring_push(const uint8_t *src, uint32_t len)
{
	if (!usb_rx_ring || !src || !len) return;
	uint32_t head = __atomic_load_n(&usb_rx_head, __ATOMIC_RELAXED);
	uint32_t tail = __atomic_load_n(&usb_rx_tail, __ATOMIC_ACQUIRE);
	uint32_t space = USB_RX_RING_MASK - ((head - tail) & USB_RX_RING_MASK);
	if (len > space) len = space;
	if (!len) return;
	uint32_t pos = head & USB_RX_RING_MASK;
	uint32_t first = USB_RX_RING_SIZE - pos;
	if (first > len) first = len;
	memcpy(usb_rx_ring + pos, src, first);
	if (len > first) memcpy(usb_rx_ring, src + first, len - first);
	__atomic_store_n(&usb_rx_head, (head + len) & USB_RX_RING_MASK, __ATOMIC_RELEASE);
	wakeup(&usb_rx_ring);
}

static int yukino_usb_open(__unused dev_t dev, __unused int f, __unused int t, __unused struct proc *p) { return 0; }
static int yukino_usb_close(__unused dev_t dev, __unused int f, __unused int t, __unused struct proc *p) { return 0; }

static int
yukino_usb_read(__unused dev_t dev, struct uio *uio, int ioflag)
{
	if (!usb_rx_ring) return ENXIO;
	size_t moved = 0;
	while (uio_resid(uio) > 0) {
		uint32_t head = __atomic_load_n(&usb_rx_head, __ATOMIC_ACQUIRE);
		uint32_t tail = __atomic_load_n(&usb_rx_tail, __ATOMIC_RELAXED);
		uint32_t avail = (head - tail) & USB_RX_RING_MASK;
		if (avail == 0U) {
			if (moved > 0U) return 0;
			if (ioflag & O_NONBLOCK) return EAGAIN;
			int ticks = (hz >= 200) ? (hz / 200) : 1;
			int rc = tsleep(&usb_rx_ring, PZERO | PCATCH, "yukusb", ticks);
			if (rc == EINTR || rc == ERESTART) return rc;
			continue;
		}
		uint32_t pos = tail & USB_RX_RING_MASK;
		uint32_t n = avail;
		if (n > USB_RX_RING_SIZE - pos) n = USB_RX_RING_SIZE - pos;
		if ((user_ssize_t)n > uio_resid(uio)) n = (uint32_t)uio_resid(uio);
		int err = uiomove((caddr_t)(usb_rx_ring + pos), (int)n, uio);
		if (err) return err;
		__atomic_store_n(&usb_rx_tail, (tail + n) & USB_RX_RING_MASK, __ATOMIC_RELEASE);
		moved += n;
	}
	return 0;
}

static int
yukino_usb_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	char kbuf[512];
	while (uio_resid(uio) > 0) {
		int n = (uio_resid(uio) > (user_ssize_t)sizeof(kbuf)) ? (int)sizeof(kbuf) : (int)uio_resid(uio);
		int err = uiomove(kbuf, n, uio);
		if (err) return err;
		pearl_usb_console_write(kbuf, n);
	}
	return 0;
}

static const struct cdevsw yukino_usb_cdevsw = {
	.d_open = yukino_usb_open, .d_close = yukino_usb_close,
	.d_read = yukino_usb_read, .d_write = yukino_usb_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset,
	.d_ttys = NULL, .d_select = eno_select, .d_mmap = eno_mmap,
	.d_strategy = eno_strat, .d_reserved_1 = eno_getc, .d_reserved_2 = eno_putc, .d_type = 0,
};

static void
yukino_usb_register_cdev(void)
{
	if (usb_cdev_registered) return;
	if (!usb_rx_ring) {
		vm_offset_t va = 0;
		if (kmem_alloc(kernel_map, &va, USB_RX_RING_SIZE,
		    KMA_DATA | KMA_ZERO | KMA_PERMANENT, VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS)
			usb_rx_ring = (uint8_t *)va;
	}
	if (!usb_rx_ring) return;
	int maj = cdevsw_add(-1, &yukino_usb_cdevsw);
	if (maj >= 0 && devfs_make_node(makedev(maj, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, "yukino_usb"))
		usb_cdev_registered = 1;
}

static uint32_t
usb_console_copy(uint64_t *pos, char *out, uint32_t max)
{
	if (!usb_console_ring)
		return 0;
	uint64_t total = __atomic_load_n(&usb_console_committed, __ATOMIC_ACQUIRE);
	uint64_t avail;
	if (*pos > total)
		*pos = total;
	if (total - *pos > USB_CONSOLE_RING_SIZE)
		*pos = total - USB_CONSOLE_RING_SIZE;
	avail = total - *pos;
	if (avail > max)
		avail = max;
	for (uint64_t i = 0; i < avail; i++)
		out[i] = usb_console_ring[(*pos + i) % USB_CONSOLE_RING_SIZE];
	*pos += avail;
	return (uint32_t)avail;
}


/* ------------------------------------------------------------------ */
/* MT6893 MTU3 / IPPC / T-PHY / clocks                                 */

#define USB_MAC_PA          0x11201000UL
#define USB_IPPC_PA         0x11203e00UL
#define USB_MMIO_PAGE_PA    0x11200000UL
#define USB_MMIO_PAGE_SIZE  0x4000UL
#define USB_GIC_INTID       128U /* MT6893 DTS GIC_SPI 96, plus 32 SGI/PPI IDs. */
#define USB_POLL_LV1_MASK   ((1U << 5) | (1U << 4) | (1U << 1) | (1U << 0))
#define USB_PHY_PA          0x11e40000UL
#define USB_PHY_SIZE        0x10000UL
#define USB_TOPCKGEN_PA     0x10000000UL
#define USB_TOPCKGEN_SIZE   0x1000UL
#define TOP_CLK_CFG_UPDATE1 0x008U
#define TOP_CLK_CFG_9       0x0a0U
#define TOP_CLK_CFG_9_SET   0x0a4U
#define TOP_CLK_CFG_9_CLR   0x0a8U
#define TOP_CLK_CFG_10      0x0b0U
#define TOP_CLK_CFG_10_SET  0x0b4U
#define TOP_CLK_CFG_10_CLR  0x0b8U
#define USB_APMIXED_PA      0x1000c000UL
#define USB_APMIXED_SIZE    0x1000UL
#define APMIXED_UNIVPLL_CON0 0x308U
#define APMIXED_UNIVPLL_CON3 0x314U
#define USB_INFRACFG_PA     0x10001000UL
#define USB_INFRACFG_SIZE   0x1000UL
#define INFRA_CG2_CLR       0x0a8U
#define INFRA_CG2_STA       0x0acU
#define INFRA_USB_CG_MASK   ((1U << 31) | (1U << 1)) /* 0x80000002U */

/* USB device MAC (SSUSB_DEV_BASE = 0) */
#define U3D_LV1ISR              0x0000
#define U3D_LV1IER              0x0004
#define U3D_LV1IESR             0x0008
#define U3D_LV1IECR             0x000c
#define U3D_EPISR               0x0080
#define U3D_EPIER               0x0084
#define U3D_EPIESR              0x0088
#define U3D_EPIECR              0x008c
#define U3D_EP0CSR              0x0100
#define U3D_RXCOUNT0            0x0108
#define U3D_TX1CSR0             0x0110
#define U3D_TX1CSR1             0x0114
#define U3D_TX1CSR2             0x0118
#define U3D_RX1CSR0             0x0210
#define U3D_RX1CSR1             0x0214
#define U3D_RX1CSR2             0x0218
#define U3D_FIFO0               0x0300
#define U3D_QCR0                0x0400
#define U3D_QCR1                0x0404
#define U3D_QFCR                0x0428
#define U3D_TXQHIAR1            0x0484
#define U3D_RXQHIAR1            0x04c4
#define U3D_TXQCSR1             0x0510
#define U3D_TXQSAR1             0x0514
#define U3D_TXQCPR1             0x0518
#define U3D_RXQCSR1             0x0610
#define U3D_RXQSAR1             0x0614
#define U3D_RXQCPR1             0x0618
#define U3D_TXQHIAR(n)          (U3D_TXQHIAR1 + ((n) - 1) * 4)
#define U3D_TXQCSR(n)           (U3D_TXQCSR1 + ((n) - 1) * 0x10)
#define U3D_TXQSAR(n)           (U3D_TXQSAR1 + ((n) - 1) * 0x10)
#define U3D_TXQCPR(n)           (U3D_TXQCPR1 + ((n) - 1) * 0x10)
#define U3D_RXQHIAR(n)          (U3D_RXQHIAR1 + ((n) - 1) * 4)
#define U3D_RXQCSR(n)           (U3D_RXQCSR1 + ((n) - 1) * 0x10)
#define U3D_RXQSAR(n)           (U3D_RXQSAR1 + ((n) - 1) * 0x10)
#define U3D_RXQCPR(n)           (U3D_RXQCPR1 + ((n) - 1) * 0x10)
#define U3D_QISAR0              0x0700
#define U3D_QIESR0              0x0708
#define U3D_TQERRIR0            0x0780
#define U3D_TQERRIESR0          0x0788
#define U3D_RQERRIR0            0x07c0
#define U3D_CAP_EP0FFSZ         0x0c04
#define U3D_CAP_EPNTXFFSZ       0x0c08
#define U3D_CAP_EPNRXFFSZ       0x0c0c
#define U3D_CAP_EPINFO          0x0c10
#define U3D_MISC_CTRL           0x0c84

/* EPCTL / USB2 / USB3 blocks */
#define U3D_DEVICE_CONF             0x0800
#define U3D_EP_RST                  0x0804
#define EP0_RST                     (1U << 0)
#define U3D_DEV_LINK_INTR_ENABLE    0x0850
#define U3D_DEV_LINK_INTR           0x0854
#define U3D_USB3_CONFIG             0x141c
#define U3D_POWER_MANAGEMENT        0x2404
#define U3D_DEVICE_CONTROL          0x240c
#define DC_SESSION                  (1U << 0)
#define U3D_USB2_TEST_MODE          0x2414
#define U3D_COMMON_USB_INTR_ENABLE  0x2418
#define U3D_COMMON_USB_INTR         0x241c
#define U3D_LINK_RESET_INFO         0x2424
#define U3D_USB20_LPM_PARAMETER     0x2444
#define LPM_BESL_PARAM              ((0xfU << 4) | (4U << 8) | (0xaU << 12))
#define LPM_STALL_BITS              ((1U << 14) | (1U << 13))

/* IPPC */
#define IPPC_PW_CTRL0           0x00
#define IPPC_PW_CTRL2           0x08
#define IPPC_PW_STS1            0x10
#define IPPC_PW_STS2            0x14
#define IPPC_DEV_CAP            0x28
#define IPPC_U2_CTRL0           0x50
#define IPPC_REF_CK_CTRL        0x8c
#define IPPC_DEV_RST_CTRL       0x98
#define IPPC_HW_SUB_ID          0xa4

#define IPPC_IP_SW_RST          (1U << 0)
#define IPPC_DEV_PDN            (1U << 0)
#define IPPC_U2_DIS             (1U << 0)
#define IPPC_U2_PDN             (1U << 1)
#define IPPC_U2_HOST            (1U << 2)
#define IPPC_U2_OTG_SEL         (1U << 7)
#define IPPC_U2_FORCE_IDDIG     (1U << 11)
#define IPPC_U2_RG_IDDIG        (1U << 12)
#define IPPC_DEV_SW_RST         (1U << 0)
#define IPPC_STS1_USB_CLOCKS    ((1U << 10) | (1U << 8) | 1U)
#define IPPC_STS2_USB2_MAC      1U

/* MISC_CTRL / EP0CSR / TXCSR / RXCSR */
#define MISC_VBUS_ON            (1U << 1)
#define MISC_VBUS_FRC_EN        (1U << 0)

#define EP0_SENDSTALL           (1U << 25)
#define EP0_FIFOFULL            (1U << 23)
#define EP0_SENTSTALL           (1U << 22)
#define EP0_DPHTX               (1U << 20)
#define EP0_DATAEND             (1U << 19)
#define EP0_TXPKTRDY            (1U << 18)
#define EP0_SETUPPKTRDY         (1U << 17)
#define EP0_RXPKTRDY            (1U << 16)
#define EP0ISR                  (1U << 0)
#define EP0_MAXPKTSZ_MSK        0x3ffU
#define EP0_W1C_BITS            (~(EP0_RXPKTRDY | EP0_SETUPPKTRDY | EP0_SENTSTALL))
#define EP0_W1C_CLR_MASK        (EP0_RXPKTRDY | EP0_SETUPPKTRDY | EP0_SENTSTALL)

#define TX_DMAREQEN             (1U << 29)
#define TX_FLUSHFIFO            (1U << 20)
#define TX_TXMAXPKTSZ(x)        ((x) & 0x7ffU)
#define RX_DMAREQEN             (1U << 29)
#define RX_RXMAXPKTSZ(x)        ((x) & 0x7ffU)

#define TX_TYPE(x)              (((x) & 0x3U) << 4)
#define TX_SLOT(x)              (((x) & 0x3fU) << 8)
#define TX_FIFOSEGSIZE(x)       (((x) & 0xfU) << 16)
#define TX_FIFOADDR(x)          (((x) & 0x1fffU) << 0)
#define TX_BINTERVAL(x)         (((x) & 0xffU) << 24)
#define RX_TYPE(x)              (((x) & 0x3U) << 4)
#define RX_SLOT(x)              (((x) & 0x3fU) << 8)
#define RX_FIFOSEGSIZE(x)       (((x) & 0xfU) << 16)
#define RX_FIFOADDR(x)          (((x) & 0x1fffU) << 0)

#define TYPE_BULK               0U
#define TYPE_INT                1U

/* QMU */
#define QMU_Q_ACTIVE            (1U << 15)
#define QMU_Q_RESUME            (1U << 1)
#define QMU_Q_START             (1U << 0)
#define QMU_Q_STOP              (1U << 2)
#define QMU_TX_DONE_INT(x)      (1U << (x))
#define QMU_RX_DONE_INT(x)      (1U << (16 + (x)))
#define QMU_CS16B_EN            (1U << 0)
#define QMU_TX_ZLP(x)           (1U << (x))
#define QMU_TX_LEN_ERR(x)       (1U << (16 + (x)))
#define QMU_TX_CS_ERR(x)        (1U << (x))

#define GPD_HWO                 (1U << 0)
#define GPD_ZLP                 (1U << 6)
#define GPD_IOC                 (1U << 7)
#define GPD_OLD_ZLP             (1U << 29)

/* T-PHY V2 */
#define PHY_V2_COM              0x300
#define PHY_USBPHYACR0          (PHY_V2_COM + 0x000)
#define PHY_USBPHYACR1          (PHY_V2_COM + 0x004)
#define PHY_USBPHYACR2          (PHY_V2_COM + 0x008)
#define PHY_USBPHYACR4          (PHY_V2_COM + 0x010)
#define PHY_USBPHYACR5          (PHY_V2_COM + 0x014)
#define PHY_USBPHYACR6          (PHY_V2_COM + 0x018)
#define PHY_U2PHYACR4           (PHY_V2_COM + 0x020)
#define PHY_U2PHYDCR0           (PHY_V2_COM + 0x060)
#define PHY_U2PHYDTM0           (PHY_V2_COM + 0x068)
#define PHY_U2PHYDTM1           (PHY_V2_COM + 0x06c)
#define PHY_U2PHYDMON1          (PHY_V2_COM + 0x074)
#define PHY_V2_U3_PHYA_REG1     0xb04
#define PHY_V2_U2FREQ           0x100
#define PHY_U2FREQ_FMCR0        (PHY_V2_U2FREQ + 0x00)
#define PHY_U2FREQ_VALUE        (PHY_V2_U2FREQ + 0x0c)
#define PHY_U2FREQ_FMMONR1      (PHY_V2_U2FREQ + 0x10)
#define PHY_PA5_HSTX_SRCAL_EN   (1U << 15)
#define PHY_PA5_HSTX_SRCTRL     (0x7U << 12)
#define PHY_FM_FRCK_EN          (1U << 8)
#define PHY_FM_FREQDET_EN       (1U << 24)
#define PHY_FM_VALID            (1U << 0)
#define PHY_DTM0_FORCE_UART     (1U << 26)
#define PHY_DTM0_FORCE_DATAIN   (1U << 23)
#define PHY_DTM0_FORCE_DM_PD    (1U << 21)
#define PHY_DTM0_FORCE_DP_PD    (1U << 20)
#define PHY_DTM0_FORCE_XCVRSEL  (1U << 19)
#define PHY_DTM0_FORCE_SUSPEND  (1U << 18)
#define PHY_DTM0_FORCE_TERMSEL  (1U << 17)
#define PHY_DTM0_FORCE_OPMODE   (1U << 16)
#define PHY_DTM0_UTMI_MUXSEL    (1U << 15)
#define PHY_DTM0_RG_RESET       (1U << 14)
#define PHY_DTM0_DATAIN         (0xfU << 10)
#define PHY_DTM0_RG_TXVALIDH    (1U << 9)
#define PHY_DTM0_RG_TXVALID     (1U << 8)
#define PHY_DTM0_DM_PD          (1U << 7)
#define PHY_DTM0_DP_PD          (1U << 6)
#define PHY_DTM0_XCVRSEL        (3U << 4)
#define PHY_DTM0_RG_SUSPENDM    (1U << 3)
#define PHY_DTM0_TERMSEL        (1U << 2)
#define PHY_DTM0_RG_OPMODE      (3U << 0)
#define PHY_DTM0_CLR_MASK       ((3U << 30) | (0xfU << 26) | (3U << 24) | \
    PHY_DTM0_FORCE_DATAIN | (1U << 22) | PHY_DTM0_FORCE_DM_PD | \
    PHY_DTM0_FORCE_DP_PD | PHY_DTM0_FORCE_XCVRSEL | PHY_DTM0_FORCE_SUSPEND | \
    PHY_DTM0_FORCE_TERMSEL | PHY_DTM0_FORCE_OPMODE | PHY_DTM0_UTMI_MUXSEL | \
    PHY_DTM0_RG_RESET | PHY_DTM0_DATAIN | PHY_DTM0_RG_TXVALIDH | \
    PHY_DTM0_RG_TXVALID | PHY_DTM0_DM_PD | PHY_DTM0_DP_PD | \
    PHY_DTM0_XCVRSEL | PHY_DTM0_TERMSEL | PHY_DTM0_RG_OPMODE)
#define PHY_DTM1_FORCE_VBUSVALID (1U << 13)
#define PHY_DTM1_FORCE_SESSEND  (1U << 12)
#define PHY_DTM1_FORCE_BVALID   (1U << 11)
#define PHY_DTM1_FORCE_AVALID   (1U << 10)
#define PHY_DTM1_FORCE_IDDIG    (1U << 9)
#define PHY_DTM1_RG_IDDIG       (1U << 1)
#define PHY_DTM1_VBUSVALID      (1U << 5)
#define PHY_DTM1_SESSEND        (1U << 4)
#define PHY_DTM1_BVALID         (1U << 3)
#define PHY_DTM1_AVALID         (1U << 2)

/* endpoints (pure CDC-ACM: EP1 INT IN, EP2 BULK OUT, EP3 BULK IN) */
#define USB_EP_INT_IN           1
#define USB_EP_BULK_OUT         2
#define USB_EP_BULK_IN_NUM      3

#define CFG_TOTAL               67
#define DMA_SIZE                0x10000 /* 64 KiB dynamic DMA window */
#define GPD_COUNT               8
#define GPD_STRIDE              64
#define TX_BUF_SIZE             1024
#define CDC_TX_BUF_SIZE         (GPD_COUNT * TX_BUF_SIZE)
#define RX_GPD_COUNT            8
#define RX_BUF_SIZE             4096
#define USB_EP0_MAX_PACKET      64
#define USB_FS_BULK_MAX_PACKET  64
#define USB_HS_BULK_MAX_PACKET  512
#define USB_CDC_NOTIFY_PACKET   16
#define USB_FS_NOTIFY_INTERVAL  10
#define USB_HS_NOTIFY_INTERVAL  7
#define USB_LINK_SPEED_MASK     7U
#define USB_LINK_HIGH_SPEED     3U
#define USB_FIFO_UNIT           512

struct qmu_gpd {
	uint32_t dw0_info;
	uint32_t next_gpd;
	uint32_t buffer;
	uint32_t dw3_info;
} __attribute__((packed));

struct usb_softc {
	volatile uint32_t *mac;
	volatile uint32_t *ippc;
	volatile uint32_t *phy;
	volatile uint32_t *topckgen;
	volatile uint32_t *apmixed;
	volatile uint32_t *infracfg_ao;
	uint32_t mmio_posted;

	uint8_t *dma;
	uint64_t dma_pa;
	struct qmu_gpd *gpd;
	uint64_t gpd_pa;
	uint8_t *txbuf;
	uint64_t txbuf_pa;

	uint32_t hw_version;
	uint32_t epinfo;
	uint32_t gen2cp;
	uint32_t u3_ip;
	uint32_t configured;
	uint32_t dtr;
	uint32_t pending_dtr;
	uint32_t dtr_pending;
	uint32_t connected;
	uint32_t tx_ready;
	uint32_t tx_busy;
	uint32_t tx_index;
	uint32_t tx_enq;
	uint32_t tx_wait;
	uint32_t tx_diag;
	uint32_t tx_packets;
	uint32_t tx_errors;
	uint32_t ui_stage;

	uint32_t ep0_state;
	const uint8_t *ep0_ptr;
	uint32_t ep0_len;
	uint32_t ep0_sent;
	uint32_t ep0_zlp;
	uint32_t ep0_wait;
	uint32_t ep0_tx_armed;
	uint32_t ep0_diag;
	uint32_t ep0_status_done;
	uint32_t ep0_status_wait;
	uint8_t ep0_buf[128];
	uint8_t line_coding[7];
	uint32_t line_coding_valid;
	uint32_t setup_count;
	uint8_t last_setup[8];
	uint32_t last_common;
	uint32_t last_link;
	uint32_t last_devconf;
	uint32_t lv1_status;
	uint32_t lv1_events;
	uint64_t log_pos;
	int hs_fm;
	int hs_calib;
};

static struct usb_softc usb;
static boolean_t usb_started;
static int usb_high_speed;
static struct qmu_gpd *rx_gpd;
static uint64_t rx_gpd_pa;
static uint8_t *rxbuf;
static uint64_t rxbuf_pa;
static uint32_t rx_index, rx_ready;

static LCK_GRP_DECLARE(usb_control_group, "pearl_usb_control");
static LCK_MTX_DECLARE(usb_control_lock, &usb_control_group);

/* Staged binary-search diagnostics (yukino-usb=1..4) exposed to AppleCLCD HUD. */
extern int yukino_pwrap_read16(uint32_t addr, uint16_t *out);
extern int yukino_pwrap_write16(uint32_t addr, uint16_t val);

static volatile uint32_t usb_diag_mode;
static volatile uint32_t usb_diag_stage;
static volatile int32_t usb_diag_err;
static volatile uint32_t usb_diag_sts1;
static volatile uint32_t usb_diag_sts2;
static uint32_t usb_boot_delay_sec = 22U;
static volatile uint32_t usb_diag_rst;
static volatile uint32_t usb_diag_su;
static volatile uint32_t usb_diag_cfg;
static volatile uint32_t usb_diag_csr;
static volatile uint32_t usb_diag_rx;
static volatile uint32_t usb_diag_dc;
static volatile uint32_t usb_diag_cm;
static volatile uint32_t usb_diag_lk;
#define USB_DATA __attribute__((section("__DATA,__data")))
static USB_DATA uint8_t usb_zero2[2] = {0, 0};


void pearl_usb_enum_status(uint32_t *out);
void
pearl_usb_enum_status(uint32_t *out)
{
	if (!out)
		return;
	out[0] = usb_diag_rst;
	out[1] = usb_diag_su;
	out[2] = usb_diag_cfg;
	out[3] = usb_diag_csr;
	out[4] = usb_diag_rx;
	out[5] = usb_diag_dc;
	out[6] = usb_diag_cm;
	out[7] = usb_diag_lk;
	out[8] = (uint32_t)usb.dtr;
	out[9] = (uint32_t)usb.log_pos;
}

static void __attribute__((noinline))
usb_diag_set(uint32_t stage, int32_t err)
{
	usb_diag_err = err;
	__asm__ volatile("dmb ishst" ::: "memory");
	usb_diag_stage = stage;
}

static void __attribute__((noinline))
usb_sleep_us(uint32_t wait_us)
{
	uint64_t deadline;
	clock_interval_to_deadline(wait_us, NSEC_PER_USEC, &deadline);
	(void)assert_wait_deadline((event_t)&usb_started, THREAD_UNINT, deadline);
	thread_block(THREAD_CONTINUE_NULL);
}

static void __attribute__((noinline))
usb_diag_step(uint32_t stage)
{
	usb_diag_set(stage, 0);
	usb_sleep_us(50000U);
}

void pearl_usb_debug_status(uint32_t *, uint32_t *, int32_t *, uint32_t *, uint32_t *);
void
pearl_usb_debug_status(uint32_t *mode_out, uint32_t *stage_out,
    int32_t *err_out, uint32_t *sts1_out, uint32_t *sts2_out)
{
	uint32_t st = usb_diag_stage;
	__asm__ volatile("dmb ishld" ::: "memory");
	if (mode_out)
		*mode_out = usb_diag_mode;
	if (stage_out)
		*stage_out = st;
	if (err_out)
		*err_out = usb_diag_err;
	if (sts1_out)
		*sts1_out = usb_diag_sts1;
	if (sts2_out)
		*sts2_out = usb_diag_sts2;
}

/* standard/class requests */
#define USB_REQ_GET_STATUS        0
#define USB_REQ_CLEAR_FEATURE     1
#define USB_REQ_SET_FEATURE       3
#define USB_REQ_SET_ADDRESS       5
#define USB_REQ_GET_DESCRIPTOR    6
#define USB_REQ_GET_CONFIGURATION 8
#define USB_REQ_SET_CONFIGURATION 9
#define USB_REQ_GET_INTERFACE     10
#define USB_REQ_SET_INTERFACE     11

#define USB_DT_DEVICE             1
#define USB_DT_CONFIG             2
#define USB_DT_STRING             3
#define USB_DT_INTERFACE          4
#define USB_DT_ENDPOINT           5
#define USB_DT_DEVICE_QUALIFIER   6
#define USB_DT_OTHER_SPEED_CONFIG 7
#define USB_ENDPOINT_XFER_MASK    3U
#define USB_ENDPOINT_XFER_BULK    2U
#define USB_ENDPOINT_XFER_INT     3U

#define USB_DIR_IN                0x80
#define USB_TYPE_MASK             0x60
#define USB_TYPE_STANDARD         0x00
#define USB_RECIP_MASK            0x1f

/* EP0 states */
#define EP0_SETUP                 0
#define EP0_TX                    1
#define EP0_RX                    2
#define EP0_TX_END                3
#define EP0_STATUS                4

static uint32_t __attribute__((noinline)) rd(volatile uint32_t *base, uint32_t off)
{
	uint32_t value = base[off >> 2];
	__asm__ volatile("dmb oshld" ::: "memory");
	return value;
}

static inline void fifo_wr32(uint32_t value)
{
	usb.mac[U3D_FIFO0 >> 2] = value;
}

static void __attribute__((noinline)) wr(volatile uint32_t *base, uint32_t off, uint32_t value)
{
	__asm__ volatile("dmb oshst" ::: "memory");
	base[off >> 2] = value;
}

static inline void wr16(volatile uint32_t *base, uint32_t off, uint16_t value)
{
	__asm__ volatile("dmb oshst" ::: "memory");
	*(volatile uint16_t *)((volatile uint8_t *)base + off) = value;
}

static inline void wr8(volatile uint32_t *base, uint32_t off, uint8_t value)
{
	__asm__ volatile("dmb oshst" ::: "memory");
	*(volatile uint8_t *)((volatile uint8_t *)base + off) = value;
}

static void __attribute__((noinline))
usb_rmw(volatile uint32_t *base, uint32_t off, uint32_t clr, uint32_t set)
{
	wr(base, off, (rd(base, off) & ~clr) | set);
}

#define usb_setbits(b, o, s) usb_rmw((b), (o), 0U, (s))
#define usb_clrbits(b, o, c) usb_rmw((b), (o), (c), 0U)

static void __attribute__((noinline))
usb_pulse(volatile uint32_t *base, uint32_t off, uint32_t bits, uint32_t us)
{
	usb_setbits(base, off, bits);
	if (us)
		delay(us);
	usb_clrbits(base, off, bits);
}

static void usb_cache_clean(const void *address, uint32_t len)
{
	CleanPoC_DcacheRegion_Force((vm_offset_t)address, len);
}

static void usb_cache_invalidate(const void *address, uint32_t len)
{
	uintptr_t start = (uintptr_t)address & ~(uintptr_t)63;
	uintptr_t end = ((uintptr_t)address + len + 63) & ~(uintptr_t)63;
	for (uintptr_t p = start; p < end; p += 64)
		__asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
	__asm__ volatile("dsb sy" ::: "memory");
}

/* ------------------------------------------------------------------ */
/* CDC-ACM descriptors                                                 */

static const uint8_t usb_device_desc[18] = {
	18, USB_DT_DEVICE,
	0x00, 0x02,             /* USB 2.0 */
	0x02, 0x00, 0x00,       /* Communications and CDC Control */
	USB_EP0_MAX_PACKET,
	0x6b, 0x1d,             /* idVendor 0x1d6b */
	0x04, 0x01,             /* idProduct 0x0104 */
	0x00, 0x01,             /* bcdDevice */
	1, 2, 3,                /* strings */
	1,                      /* configurations */
};

static const uint8_t usb_config_desc[CFG_TOTAL] = {
	/* configuration */
	9, USB_DT_CONFIG, CFG_TOTAL & 0xff, CFG_TOTAL >> 8,
	2,                      /* interfaces */
	1,                      /* configuration value */
	0,
	0x80, 0x32,             /* bus powered, 100 mA */

	/* CDC control interface 0 */
	9, USB_DT_INTERFACE, 0, 0, 1, 0x02, 0x02, 0x01, 0,
	5, 0x24, 0x00, 0x10, 0x01, /* header */
	5, 0x24, 0x01, 0x00, 0x01, /* call management */
	4, 0x24, 0x02, 0x02,       /* ACM */
	5, 0x24, 0x06, 0x00, 0x01, /* union */
	7, USB_DT_ENDPOINT, 0x81, 0x03, 0x10, 0x00, 0x0a,

	/* CDC data interface 1 */
	9, USB_DT_INTERFACE, 1, 0, 2, 0x0a, 0x00, 0x00, 0,
	7, USB_DT_ENDPOINT, 0x02, 0x02, 0x40, 0x00, 0x00,
	7, USB_DT_ENDPOINT, 0x83, 0x02, 0x40, 0x00, 0x00,
};

static const uint8_t usb_qualifier_desc[10] = {
	10, USB_DT_DEVICE_QUALIFIER,
	0x00, 0x02, 0x02, 0x00, 0x00, 0x40, 1, 0,
};

static uint8_t usb_string_buf[96];
static uint8_t usb_string_len;

static uint8_t *
usb_make_string(const char *s, uint8_t *out, uint8_t max)
{
	unsigned n = 0;
	while (s[n] && n < (unsigned)((max - 2) / 2))
		n++;
	out[0] = (uint8_t)(2 + n * 2);
	out[1] = USB_DT_STRING;
	for (unsigned i = 0; i < n; i++) {
		out[2 + i * 2] = (uint8_t)s[i];
		out[3 + i * 2] = 0;
	}
	usb_string_len = out[0];
	return out;
}

static const uint8_t usb_lang_desc[4] = {4, USB_DT_STRING, 0x09, 0x04};

/* ------------------------------------------------------------------ */
/* QMU TX / RX & endpoint configuration                                */

static uint32_t
usb_gpd_tx_ext(uint64_t buf_pa, uint64_t next_pa)
{
	uint32_t buf_hi = (uint32_t)((buf_pa >> 32) & 0xf);
	uint32_t next_hi = (uint32_t)((next_pa >> 32) & 0xf);

	if (usb.gen2cp)
		return (buf_hi << 24) | (next_hi << 28);
	return (buf_hi << 16) | (next_hi << 20);
}

static struct qmu_gpd *
usb_gpd_at(unsigned index)
{
	return (struct qmu_gpd *)((uint8_t *)usb.gpd + index * GPD_STRIDE);
}

static void
usb_gpd_invalidate(unsigned index)
{
	uintptr_t line = (uintptr_t)usb_gpd_at(index);
	__asm__ volatile("dc ivac, %0\n\tdsb sy" :: "r"(line) : "memory");
}

static uint64_t
usb_tx_current(void)
{
	uint32_t low = rd(usb.mac, U3D_TXQCPR(USB_EP_BULK_IN_NUM));
	uint32_t high = rd(usb.mac, U3D_TXQHIAR(USB_EP_BULK_IN_NUM));
	return (uint64_t)low | ((uint64_t)((high >> 8) & 0xfU) << 32);
}

static void
usb_gpd_init_ring(void)
{
	bzero(usb.gpd, GPD_COUNT * GPD_STRIDE);
	for (unsigned i = 0; i < GPD_COUNT; i++) {
		uint64_t next = usb.gpd_pa +
		    (uint64_t)((i + 1) % GPD_COUNT) * GPD_STRIDE;
		struct qmu_gpd *g = usb_gpd_at(i);

		g->dw0_info = usb_gpd_tx_ext(usb.txbuf_pa, next);
		g->next_gpd = (uint32_t)next;
		g->buffer = (uint32_t)usb.txbuf_pa;
	}
	usb_cache_clean(usb.gpd, GPD_COUNT * GPD_STRIDE);
}

static void __attribute__((noinline))
usb_q_resume(uint32_t qcsr)
{
	wr(usb.mac, qcsr, QMU_Q_RESUME);
	if (!(rd(usb.mac, qcsr) & QMU_Q_ACTIVE))
		wr(usb.mac, qcsr, QMU_Q_RESUME);
}

static int __attribute__((noinline))
usb_q_stop(uint32_t queue, uint32_t flush_reg)
{
	if (rd(usb.mac, queue) & QMU_Q_ACTIVE) {
		wr(usb.mac, queue, QMU_Q_STOP);
		if (flush_reg)
			usb_setbits(usb.mac, flush_reg, TX_FLUSHFIFO);
		for (unsigned spin = 0; spin < 1000; ++spin) {
			if (!(rd(usb.mac, queue) & QMU_Q_ACTIVE))
				return 0;
			delay(1);
		}
		return -1;
	}
	return 0;
}

static void
usb_tx_resume(void)
{
	usb_q_resume(U3D_TXQCSR(USB_EP_BULK_IN_NUM));
}

static int
usb_tx_stop(void)
{
	uint32_t flush = U3D_TX1CSR0 + (USB_EP_BULK_IN_NUM - 1U) * 0x10U;
	usb.configured = 0;
	usb.dtr = 0;
	usb.tx_ready = 0;
	if (usb_q_stop(U3D_TXQCSR(USB_EP_BULK_IN_NUM), flush))
		return -1;
	usb_setbits(usb.mac, flush, TX_FLUSHFIFO);
	wr(usb.mac, U3D_QISAR0, QMU_TX_DONE_INT(USB_EP_BULK_IN_NUM));
	usb.tx_busy = 0;
	usb.tx_enq = 0;
	usb.tx_index = 0;
	usb.tx_wait = 0;
	return 0;
}

static int
usb_tx_start(void)
{
	if (rd(usb.mac, U3D_TXQCSR(USB_EP_BULK_IN_NUM)) & QMU_Q_ACTIVE)
		return -1;
	usb_gpd_init_ring();
	wr(usb.mac, U3D_TXQSAR(USB_EP_BULK_IN_NUM), (uint32_t)usb.gpd_pa);
	uint32_t high = rd(usb.mac, U3D_TXQHIAR(USB_EP_BULK_IN_NUM));
	high = (high & ~0xfU) | (uint32_t)((usb.gpd_pa >> 32) & 0xfU);
	wr(usb.mac, U3D_TXQHIAR(USB_EP_BULK_IN_NUM), high);
	usb_setbits(usb.mac, U3D_QCR1, QMU_TX_ZLP(USB_EP_BULK_IN_NUM));
	wr(usb.mac, U3D_QISAR0, QMU_TX_DONE_INT(USB_EP_BULK_IN_NUM));
	wr(usb.mac, U3D_QIESR0, QMU_TX_DONE_INT(USB_EP_BULK_IN_NUM));
	wr(usb.mac, U3D_TQERRIESR0, QMU_TX_LEN_ERR(USB_EP_BULK_IN_NUM) |
	    QMU_TX_CS_ERR(USB_EP_BULK_IN_NUM));
	wr(usb.mac, U3D_TXQCSR(USB_EP_BULK_IN_NUM), QMU_Q_START);
	usb.tx_enq = 0;
	usb.tx_busy = 0;
	usb.tx_index = 0;
	usb.tx_wait = 0;
	usb.tx_diag = 0;
	usb.tx_ready = 1;
	return 0;
}

static struct qmu_gpd *
usb_rx_gpd_at(unsigned index)
{
	return (struct qmu_gpd *)((uint8_t *)rx_gpd + index * GPD_STRIDE);
}

static uint8_t
usb_gpd_checksum(uint8_t *g)
{
	uint32_t sum = 1;
	g[1] = 0;
	__asm__ volatile("dsb sy" ::: "memory");
	for (unsigned i = 0; i < 16; i++)
		sum += g[i];
	return (uint8_t)(0xffu - (sum & 0xffu));
}

static void
usb_rx_arm(unsigned index)
{
	struct qmu_gpd *g = usb_rx_gpd_at(index);
	uint64_t next = rx_gpd_pa +
	    (uint64_t)((index + 1) % RX_GPD_COUNT) * GPD_STRIDE;
	uint64_t buf = rxbuf_pa + (uint64_t)index * RX_BUF_SIZE;

	bzero(g, GPD_STRIDE);
	g->dw0_info = (RX_BUF_SIZE << 16) | GPD_IOC;
	g->next_gpd = (uint32_t)next;
	g->buffer = (uint32_t)buf;
	((uint8_t *)g)[14] = (uint8_t)(((buf >> 32) & 0xf) |
	    (((next >> 32) & 0xf) << 4));
	((uint8_t *)g)[1] = usb_gpd_checksum((uint8_t *)g);
	usb_cache_clean(g, GPD_STRIDE);
	g->dw0_info |= GPD_HWO;
	usb_cache_clean(g, GPD_STRIDE);
}

static int
usb_rx_start(void)
{
	if (!usb.mac || !rx_gpd || !rxbuf)
		return -1;
	if (rd(usb.mac, U3D_RXQCSR(USB_EP_BULK_OUT)) & QMU_Q_ACTIVE)
		return -1;
	bzero(rx_gpd, RX_GPD_COUNT * GPD_STRIDE);
	rx_index = 0;
	for (unsigned i = 0; i < RX_GPD_COUNT; i++)
		usb_rx_arm(i);
	wr(usb.mac, U3D_RXQHIAR(USB_EP_BULK_OUT),
	    (uint32_t)((rx_gpd_pa >> 32) & 0xf));
	wr(usb.mac, U3D_RXQSAR(USB_EP_BULK_OUT), (uint32_t)rx_gpd_pa);
	wr(usb.mac, U3D_QISAR0, QMU_RX_DONE_INT(USB_EP_BULK_OUT));
	wr(usb.mac, U3D_QIESR0, QMU_RX_DONE_INT(USB_EP_BULK_OUT));
	wr(usb.mac, U3D_RQERRIR0, 0xffffffffU);
	wr(usb.mac, U3D_RXQCSR(USB_EP_BULK_OUT), QMU_Q_START);
	rx_ready = 1;
	return 0;
}

static int
usb_rx_stop(unsigned endpoint)
{
	if (usb_q_stop(U3D_RXQCSR(endpoint), 0U))
		return -1;
	wr(usb.mac, U3D_QISAR0, QMU_RX_DONE_INT(endpoint));
	return 0;
}

static uint32_t
usb_rx_poll(void)
{
	if (!rx_ready || !usb.mac)
		return 0U;
	uint32_t status = rd(usb.mac, U3D_QISAR0) &
	    QMU_RX_DONE_INT(USB_EP_BULK_OUT);
	if (status)
		wr(usb.mac, U3D_QISAR0, status);
	uint32_t errors = rd(usb.mac, U3D_RQERRIR0);
	if (errors)
		wr(usb.mac, U3D_RQERRIR0, errors);

	uint32_t total_rx = 0U;
	for (unsigned n = 0; n < RX_GPD_COUNT; n++) {
		unsigned i = rx_index;
		volatile struct qmu_gpd *g = (volatile struct qmu_gpd *)usb_rx_gpd_at(i);
		usb_cache_invalidate((const void *)g, GPD_STRIDE);
		if (g->dw0_info & GPD_HWO)
			break;
		uint32_t actual_len = g->dw3_info & 0xFFFFU;
		if (actual_len > RX_BUF_SIZE)
			actual_len = RX_BUF_SIZE;
		if (actual_len > 0U && rxbuf && usb_rx_ring) {
			uint8_t *src = rxbuf + (size_t)i * RX_BUF_SIZE;
			usb_cache_invalidate(src, actual_len);
			usb_rx_ring_push(src, actual_len);
			total_rx += actual_len;
		}
		usb_rx_arm(i);
		rx_index = (i + 1) % RX_GPD_COUNT;
	}

	usb_q_resume(U3D_RXQCSR(USB_EP_BULK_OUT));
	return total_rx;
}

static int
usb_stop_data_endpoints(void)
{
	int failed = usb_tx_stop();
	rx_ready = 0;
	failed |= usb_rx_stop(USB_EP_BULK_OUT);
	return failed;
}

static int
usb_link_is_high_speed(void)
{
	return (rd(usb.mac, U3D_DEVICE_CONF) & USB_LINK_SPEED_MASK) ==
	    USB_LINK_HIGH_SPEED;
}

static unsigned
usb_bulk_max_packet(int high_speed)
{
	return high_speed ? USB_HS_BULK_MAX_PACKET : USB_FS_BULK_MAX_PACKET;
}

static void
usb_ep_config(unsigned epnum, int in, unsigned type, unsigned maxp,
    unsigned interval, unsigned fifo, unsigned segsz, unsigned slot)
{
	uint32_t base = (in ? U3D_TX1CSR0 : U3D_RX1CSR0) + (epnum - 1U) * 0x10U;
	uint32_t csr2 = TX_FIFOADDR(fifo >> 4) | TX_FIFOSEGSIZE(segsz);
	if (in && type == TYPE_INT)
		csr2 |= TX_BINTERVAL(interval);
	wr(usb.mac, base, TX_TXMAXPKTSZ(maxp) | TX_DMAREQEN);
	wr(usb.mac, base + 4U, TX_TYPE(type) | TX_SLOT(slot));
	wr(usb.mac, base + 8U, csr2);
}

static int
usb_ep_configure_all(void)
{
	uint32_t tx_bytes = rd(usb.mac, U3D_CAP_EPNTXFFSZ);
	uint32_t rx_bytes = rd(usb.mac, U3D_CAP_EPNRXFFSZ);
	uint32_t tx_units = tx_bytes / USB_FIFO_UNIT, rx_units = rx_bytes / USB_FIFO_UNIT;
	uint32_t tx_base = 0, rx_base = 0;
	if (!usb.u3_ip) {
		tx_units >>= 1;
		rx_units = tx_units;
		tx_base = USB_EP0_MAX_PACKET;
		rx_base = tx_base + tx_units * USB_FIFO_UNIT;
	}
	if (tx_bytes > 0x20000U || rx_bytes > 0x20000U || tx_units < 3 || rx_units < 2)
		return -1;
	if (usb_stop_data_endpoints())
		return -1;
	int high_speed = usb_link_is_high_speed();
	unsigned bulk_maxp = usb_bulk_max_packet(high_speed);
	unsigned notify_interval = high_speed ? USB_HS_NOTIFY_INTERVAL :
	    USB_FS_NOTIFY_INTERVAL;
	usb_ep_config(USB_EP_INT_IN, 1, TYPE_INT, USB_CDC_NOTIFY_PACKET,
	    notify_interval, tx_base, 9, 0);
	usb_ep_config(USB_EP_BULK_OUT, 0, TYPE_BULK, bulk_maxp, 0,
	    rx_base, 9, 1);
	usb_ep_config(USB_EP_BULK_IN_NUM, 1, TYPE_BULK, bulk_maxp, 0,
	    tx_base + USB_FIFO_UNIT, 9, 1);
	if (usb_tx_start() || usb_rx_start()) {
		(void)usb_stop_data_endpoints();
		return -1;
	}
	usb.configured = 1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* EP0 control transfers                                               */

static void
usb_ep0_fifo_write(const uint8_t *src, unsigned len)
{
	unsigned i = 0;
	while (i + 4 <= len) {
		uint32_t w = (uint32_t)src[i] | ((uint32_t)src[i + 1] << 8) |
		    ((uint32_t)src[i + 2] << 16) | ((uint32_t)src[i + 3] << 24);
		fifo_wr32(w);
		i += 4;
	}
	if (len - i >= 2) {
		wr16(usb.mac, U3D_FIFO0,
		    (uint16_t)(src[i] | (src[i + 1] << 8)));
		i += 2;
	}
	if (i < len)
		wr8(usb.mac, U3D_FIFO0, src[i]);
}

static void
usb_ep0_fifo_read(uint8_t *dst, unsigned len)
{
	for (unsigned i = 0; i < len;) {
		uint32_t w = rd(usb.mac, U3D_FIFO0);
		for (unsigned j = 0; j < 4U && i < len; j++, i++, w >>= 8)
			dst[i] = (uint8_t)w;
	}
}

static void usb_ep0_poll_tx(void);

static void __attribute__((noinline))
usb_ep0_abort(void)
{
	usb.ep0_state = EP0_SETUP;
	usb.ep0_len = 0;
	usb.ep0_sent = 0;
	usb.ep0_ptr = NULL;
	usb.ep0_zlp = 0;
	usb.ep0_tx_armed = 0;
	usb.dtr_pending = 0;
}

static void
usb_ep0_send(const uint8_t *data, unsigned len, unsigned wlength)
{
	if (!data)
		len = 0;
	if (len > wlength)
		len = wlength;
	usb.ep0_ptr = data;
	usb.ep0_len = len;
	usb.ep0_sent = 0;
	usb.ep0_state = EP0_TX;
	usb.ep0_zlp = len < wlength && len % USB_EP0_MAX_PACKET == 0;
	usb_ep0_poll_tx();
}

static void
usb_ep0_stall(uint32_t pktrdy)
{
	uint32_t csr = rd(usb.mac, U3D_EP0CSR) & EP0_W1C_BITS;
	wr(usb.mac, U3D_EP0CSR, csr | EP0_SENDSTALL | pktrdy);
	usb_ep0_abort();
}

static void
usb_ep0_start_status(uint32_t csr)
{
	usb.ep0_state = EP0_STATUS;
	wr(usb.mac, U3D_EP0CSR, csr | EP0_DATAEND);
}

static void
usb_ep0_status(void)
{
	uint32_t csr = rd(usb.mac, U3D_EP0CSR) & EP0_W1C_BITS;
	usb_ep0_start_status(csr | EP0_SETUPPKTRDY);
}

static const uint8_t *
usb_config_descriptor(unsigned type, unsigned *len)
{
	static uint8_t config[CFG_TOTAL];
	*len = sizeof(usb_config_desc);
	int high_speed = usb_link_is_high_speed();
	if (type == USB_DT_OTHER_SPEED_CONFIG)
		high_speed = !high_speed;
	if (!high_speed && type == USB_DT_CONFIG)
		return usb_config_desc;

	memcpy(config, usb_config_desc, sizeof(usb_config_desc));
	config[1] = (uint8_t)type;
	if (high_speed) {
		_Static_assert(sizeof(usb_config_desc) == 67, "cfg");
		config[43] = USB_HS_NOTIFY_INTERVAL;
		config[57] = config[64] = USB_HS_BULK_MAX_PACKET & 0xff;
		config[58] = config[65] = USB_HS_BULK_MAX_PACKET >> 8;
	}
	return config;
}

static void
usb_get_descriptor(uint16_t wvalue, uint16_t wlength)
{
	unsigned type = (wvalue >> 8) & 0xff;
	unsigned index = wvalue & 0xff;
	const uint8_t *data = NULL;
	unsigned len = 0;

	switch (type) {
	case USB_DT_DEVICE:
		data = usb_device_desc;
		len = sizeof(usb_device_desc);
		break;
	case USB_DT_CONFIG:
	case USB_DT_OTHER_SPEED_CONFIG:
		if (index != 0 ||
		    (type == USB_DT_OTHER_SPEED_CONFIG && !usb_high_speed)) {
			usb_ep0_stall(0);
			return;
		}
		data = usb_config_descriptor(type, &len);
		break;
	case USB_DT_DEVICE_QUALIFIER:
		if (usb_high_speed && !index) {
			data = usb_qualifier_desc;
			len = sizeof(usb_qualifier_desc);
		}
		break;
	case USB_DT_STRING:
		if (index == 0) {
			data = usb_lang_desc;
			len = sizeof(usb_lang_desc);
		} else if (index <= 3U) {
			const char *s = index == 1U ? "MediaTek" :
			    (index == 2U ? "Chopin XNU Serial" : "0001");
			data = usb_make_string(s, usb_string_buf, sizeof(usb_string_buf));
			len = usb_string_len;
		}
		break;
	default:
		break;
	}

	if (!data) {
		usb_ep0_stall(0);
		return;
	}
	usb_ep0_send(data, len, wlength);
}

static void
usb_handle_setup(const uint8_t *s)
{
	uint8_t bmRequestType = s[0];
	uint8_t bRequest = s[1];
	uint16_t wValue = (uint16_t)(s[2] | (s[3] << 8));
	uint16_t wIndex = (uint16_t)(s[4] | (s[5] << 8));
	uint16_t wLength = (uint16_t)(s[6] | (s[7] << 8));
	uint32_t csr = rd(usb.mac, U3D_EP0CSR) & EP0_W1C_BITS;

	if (wLength) {
		uint32_t direction = (bmRequestType & USB_DIR_IN) ? EP0_DPHTX : 0;
		wr(usb.mac, U3D_EP0CSR,
		    (csr & ~EP0_DPHTX) | EP0_SETUPPKTRDY | direction);
	}

	if ((bmRequestType & USB_TYPE_MASK) == USB_TYPE_STANDARD) {
		switch (bRequest) {
		case USB_REQ_GET_DESCRIPTOR:
			if (!wLength)
				usb_ep0_status();
			else
				usb_get_descriptor(wValue, wLength);
			return;
		case USB_REQ_SET_ADDRESS: {
			if (bmRequestType != 0 || wIndex || wLength || wValue > 127)
				goto stall;
			uint32_t conf = rd(usb.mac, U3D_DEVICE_CONF);
			conf &= ~(0x7fU << 24);
			conf |= ((uint32_t)(wValue & 0x7f) << 24);
			wr(usb.mac, U3D_DEVICE_CONF, conf);
			usb_ep0_status();
			return;
		}
		case USB_REQ_SET_CONFIGURATION:
			if (bmRequestType != 0 || wIndex || wLength || wValue > 1)
				goto stall;
			if ((wValue == 1 && usb_ep_configure_all()) ||
			    (wValue == 0 && usb_stop_data_endpoints())) {
				usb_ep0_stall(EP0_SETUPPKTRDY);
				return;
			}
			usb_ep0_status();
			return;
		case USB_REQ_GET_CONFIGURATION: {
			static const uint8_t configuration[2] = {0, 1};
			usb_ep0_send(&configuration[!!usb.configured], 1, wLength);
			return;
		}
		case USB_REQ_GET_STATUS:
			usb_ep0_send(usb_zero2, 2, wLength);
			return;
		case USB_REQ_SET_FEATURE:
		case USB_REQ_CLEAR_FEATURE:
		case USB_REQ_SET_INTERFACE:
			usb_ep0_status();
			return;
		case USB_REQ_GET_INTERFACE:
			usb_ep0_send(usb_zero2, 1, wLength);
			return;
		default:
			break;
		}
	}

	if ((bmRequestType & USB_TYPE_MASK) == 0x20 &&
	    (bmRequestType & USB_RECIP_MASK) == 1) {
		if (wIndex != 0)
			goto stall;
		switch (bRequest) {
		case 0x20: /* SET_LINE_CODING */
			if (bmRequestType != 0x21 || wValue || wLength != 7)
				goto stall;
			usb.ep0_state = EP0_RX;
			usb.ep0_len = wLength;
			usb.ep0_sent = 0;
			return;
		case 0x21: { /* GET_LINE_CODING */
			static const uint8_t lc[7] = {0x80, 0x25, 0, 0, 0, 0, 8};
			if (bmRequestType != 0xa1 || wValue || !wLength)
				goto stall;
			usb_ep0_send(usb.line_coding_valid ? usb.line_coding : lc,
			    sizeof(lc), wLength);
			return;
		}
		case 0x22: /* SET_CONTROL_LINE_STATE */
		case 0x23: /* SEND_BREAK */
			if (bmRequestType != 0x21 || wLength)
				goto stall;
			if (bRequest == 0x22) {
				usb.pending_dtr = wValue & 1U;
				usb.dtr_pending = 1;
			}
			usb_ep0_status();
			return;
		default:
			break;
		}
	}

stall:
	usb_ep0_stall(wLength ? 0 : EP0_SETUPPKTRDY);
}

static void
usb_ep0_poll_tx(void)
{
	uint32_t csr;
	unsigned n;

	if (usb.ep0_state != EP0_TX)
		return;
	csr = rd(usb.mac, U3D_EP0CSR);
	if (csr & (EP0_TXPKTRDY | EP0_FIFOFULL))
		return;
	n = usb.ep0_len - usb.ep0_sent;
	if (n > USB_EP0_MAX_PACKET)
		n = USB_EP0_MAX_PACKET;
	if (n)
		usb_ep0_fifo_write(usb.ep0_ptr + usb.ep0_sent, n);
	usb.ep0_sent += n;
	if (n < USB_EP0_MAX_PACKET ||
	    (usb.ep0_sent == usb.ep0_len && !usb.ep0_zlp))
		usb.ep0_state = EP0_TX_END;

	csr = rd(usb.mac, U3D_EP0CSR) & EP0_W1C_BITS;
	wr(usb.mac, U3D_EP0CSR, csr | EP0_TXPKTRDY);
	usb.ep0_tx_armed = !!(rd(usb.mac, U3D_EP0CSR) & EP0_FIFOFULL);
}

static void
usb_ep0_poll_rx(void)
{
	uint32_t csr = rd(usb.mac, U3D_EP0CSR);
	if (usb.ep0_state != EP0_RX || !(csr & EP0_RXPKTRDY))
		return;
	uint32_t count = rd(usb.mac, U3D_RXCOUNT0);
	if (count > usb.ep0_len - usb.ep0_sent)
		count = usb.ep0_len - usb.ep0_sent;
	usb_ep0_fifo_read(usb.ep0_buf + usb.ep0_sent, count);
	usb.ep0_sent += count;

	csr &= EP0_W1C_BITS & ~EP0_DPHTX;
	csr |= EP0_RXPKTRDY;
	if (count < USB_EP0_MAX_PACKET || usb.ep0_sent >= usb.ep0_len) {
		if (usb.ep0_sent >= 7) {
			for (unsigned i = 0; i < 7; i++)
				usb.line_coding[i] = usb.ep0_buf[i];
			usb.line_coding_valid = 1;
		}
		usb_ep0_start_status(csr);
		return;
	}
	wr(usb.mac, U3D_EP0CSR, csr);
}

static void
usb_ep0_complete_status(void)
{
	if (usb.dtr_pending)
		usb.dtr = usb.pending_dtr;
	usb_ep0_abort();
}

static void
usb_ep0_poll(void)
{
	uint32_t events = rd(usb.mac, U3D_EPISR) & rd(usb.mac, U3D_EPIER);
	events &= EP0ISR | (1U << 16);
	if (events)
		wr(usb.mac, U3D_EPISR, events);
	uint32_t csr = rd(usb.mac, U3D_EP0CSR);
	if (usb.ep0_state == EP0_STATUS &&
	    !(csr & (EP0_DATAEND | EP0_SENTSTALL)))
		usb_ep0_complete_status();

	if ((csr & EP0_SETUPPKTRDY) && usb.ep0_state != EP0_SETUP)
		usb_ep0_abort();
	if (csr & EP0_SENTSTALL) {
		uint32_t c = csr & EP0_W1C_BITS;
		c = (c & ~EP0_SENDSTALL) | EP0_SENTSTALL;
		wr(usb.mac, U3D_EP0CSR, c);
		usb_ep0_abort();
		csr = rd(usb.mac, U3D_EP0CSR);
	}

	int drained = usb.ep0_tx_armed && !(csr & (EP0_TXPKTRDY | EP0_FIFOFULL));
	if (usb.ep0_state == EP0_TX) {
		if ((events & EP0ISR) || drained)
			usb_ep0_poll_tx();
		return;
	}
	if (usb.ep0_state == EP0_TX_END) {
		if (!(events & EP0ISR) && !drained) {
			return;
		}
		usb_ep0_start_status(csr & EP0_W1C_BITS & ~EP0_TXPKTRDY);
		return;
	}
	if (usb.ep0_state == EP0_STATUS) {
		return;
	}
	if (usb.ep0_state == EP0_RX) {
		usb_ep0_poll_rx();
		return;
	}

	if (csr & EP0_SETUPPKTRDY) {
		uint8_t setup[8];
		unsigned count = rd(usb.mac, U3D_RXCOUNT0);
		if (count != sizeof(setup)) {
			usb_ep0_stall(EP0_SETUPPKTRDY);
			return;
		}
		usb_ep0_fifo_read(setup, sizeof(setup));
		usb_ep0_abort();
		usb_handle_setup(setup);
		usb.setup_count++;
		usb_diag_su++;
	}
}

/* ------------------------------------------------------------------ */
/* CDC Bulk IN console log streaming                                   */

static void
usb_tx_poll(void)
{
	uint32_t status, err;
	if (!usb.tx_ready)
		return;
	status = rd(usb.mac, U3D_QISAR0) & QMU_TX_DONE_INT(USB_EP_BULK_IN_NUM);
	if (status)
		wr(usb.mac, U3D_QISAR0, status);

	err = rd(usb.mac, U3D_TQERRIR0) &
	    (QMU_TX_LEN_ERR(USB_EP_BULK_IN_NUM) | QMU_TX_CS_ERR(USB_EP_BULK_IN_NUM));
	if (err) {
		wr(usb.mac, U3D_TQERRIR0, err);
	}
	if (!usb.tx_busy)
		return;

	uint64_t current = usb_tx_current();
	uint64_t next = usb.gpd_pa +
	    (uint64_t)((usb.tx_index + 1) % GPD_COUNT) * GPD_STRIDE;
	usb_gpd_invalidate(usb.tx_index);
	uint32_t info = ((volatile struct qmu_gpd *)usb_gpd_at(usb.tx_index))->dw0_info;
	if (!(info & GPD_HWO) && current == next) {
		usb.tx_busy = 0;
		usb.tx_wait = 0;
		return;
	}
	if (++usb.tx_wait == 6 && usb.tx_diag < 2) {
		usb.tx_diag++;
		usb_tx_resume();
	}
}

static int
usb_tx_queue(const uint8_t *data, unsigned len)
{
	if (!usb.tx_ready || usb.tx_busy || !data || !len)
		return 0;
	if (len > CDC_TX_BUF_SIZE)
		len = CDC_TX_BUF_SIZE;

	uint32_t idx = usb.tx_enq;
	struct qmu_gpd *g = usb_gpd_at(idx);
	memcpy(usb.txbuf, data, len);
	usb_cache_clean(usb.txbuf, len);

	unsigned next_index = (idx + 1) % GPD_COUNT;
	uint64_t next = usb.gpd_pa + (uint64_t)next_index * GPD_STRIDE;
	struct qmu_gpd *sentinel = usb_gpd_at(next_index);
	sentinel->dw0_info &= ~GPD_HWO;
	usb_cache_clean(sentinel, GPD_STRIDE);
	g->dw0_info = usb_gpd_tx_ext(usb.txbuf_pa, next);
	g->next_gpd = (uint32_t)next;
	g->buffer = (uint32_t)usb.txbuf_pa;
	g->dw3_info = len;
	if (len % usb_bulk_max_packet(usb_link_is_high_speed()) == 0) {
		if (usb.gen2cp)
			g->dw0_info |= GPD_ZLP;
		else
			g->dw3_info |= GPD_OLD_ZLP;
	}
	((uint8_t *)g)[1] = usb_gpd_checksum((uint8_t *)g);
	usb_cache_clean(g, GPD_STRIDE);
	__asm__ volatile("dmb sy" ::: "memory");
	g->dw0_info |= GPD_HWO | GPD_IOC;
	usb_cache_clean(g, GPD_STRIDE);

	usb.tx_index = idx;
	usb.tx_enq = next_index;
	usb.tx_busy = 1;
	usb.tx_wait = 0;
	usb_tx_resume();
	return 1;
}

static void
chopin_run_stage4_diags(void)
{
	extern void yukino_chopin_power_diag(char *buf, size_t cap);
	char pbuf[512];
	yukino_chopin_power_diag(pbuf, sizeof(pbuf));
	printf("BAT_STAT %s\n", pbuf);
	extern void yukino_chopin_connsys_probe(char *buf, size_t cap);
	yukino_chopin_connsys_probe(pbuf, sizeof(pbuf));
	printf("CONN_STAT %s\n", pbuf);
	extern void yukino_buttons_diag(char *buf, size_t cap);
	yukino_buttons_diag(pbuf, sizeof(pbuf));
	printf("BTN_STAT %s\n", pbuf);
	extern void yukino_chopin_gpu_diag(char *buf, size_t cap);
	yukino_chopin_gpu_diag(pbuf, sizeof(pbuf));
	printf("GPU_STAT %s\n", pbuf);
	extern void yukino_mali_uc_diag(char *buf, size_t cap);
	yukino_mali_uc_diag(pbuf, sizeof(pbuf));
	printf("MALI_UC %s\n", pbuf);
}

static void
usb_log_thread(__unused void *arg, __unused wait_result_t wr_unused)
{
	char chunk[TX_BUF_SIZE];
	uint32_t cfg_ticks = 0;
	int did_diags = 0;
	usb.log_pos = 0;

	for (;;) {
		int run_diags = 0;
		lck_mtx_lock(&usb_control_lock);
		if (usb.configured) {
			if (!did_diags && ++cfg_ticks >= 20U) {
				did_diags = 1;
				run_diags = 1;
			}
			uint32_t rx_got = usb_rx_poll();
			if (usb.tx_ready) {
				usb_tx_poll();
				if (usb.dtr && !usb.tx_busy) {
					uint64_t next_pos = usb.log_pos;
					uint32_t n = usb_console_copy(&next_pos,
					    chunk, sizeof(chunk));
					if (n && usb_tx_queue((const uint8_t *)chunk, n))
						usb.log_pos = next_pos;
				}
			}
			lck_mtx_unlock(&usb_control_lock);
			if (run_diags)
				chopin_run_stage4_diags();
			usb_sleep_us(rx_got ? 500U : 25000U);
			continue;
		}
		lck_mtx_unlock(&usb_control_lock);
		usb_sleep_us(50000U);
	}
}

/* ------------------------------------------------------------------ */
/* Controller init & polling                                           */

static void
usb_ep0_arm(int clear_w1c)
{
	uint32_t csr = rd(usb.mac, U3D_EP0CSR);
	if (clear_w1c)
		csr = EP0_W1C_CLR_MASK | USB_EP0_MAX_PACKET;
	else
		csr = (csr & EP0_W1C_BITS & ~(EP0_MAXPKTSZ_MSK | EP0_DPHTX | EP0_SENDSTALL)) |
		    USB_EP0_MAX_PACKET;
	wr(usb.mac, U3D_EP0CSR, csr);
	wr(usb.mac, U3D_EPIESR, EP0ISR | (1U << 16));
	usb_ep0_abort();
}

static void
usb_poll_link(void)
{
	uint32_t intr = rd(usb.mac, U3D_COMMON_USB_INTR);
	uint32_t link = rd(usb.mac, U3D_DEV_LINK_INTR);
	uint32_t conf = rd(usb.mac, U3D_DEVICE_CONF);
	usb.last_common = intr;
	usb.last_link = link;
	if (intr) {
		usb_diag_cm |= intr;
		wr(usb.mac, U3D_COMMON_USB_INTR, intr);
	}
	if (link) {
		usb_diag_lk |= link;
		wr(usb.mac, U3D_DEV_LINK_INTR, link);
	}
	if (intr & 0x4U) { /* RESET_INTR: match lk_main.bin/pearl_ref; do not pulse EP0_RST or wipe a waiting SETUP */
		usb_diag_rst++;
		(void)usb_stop_data_endpoints();
		wr(usb.mac, U3D_DEVICE_CONF, conf & ~(0x7fU << 24));
		usb.line_coding_valid = 0;
		usb.setup_count = 0;
		if (!(rd(usb.mac, U3D_EP0CSR) & EP0_SETUPPKTRDY)) {
			wr(usb.mac, U3D_EPISR, EP0ISR | (1U << 16));
			usb_ep0_arm(1);
		}
	}
	if (link & 1U) { /* SSUSB_DEV_SPEED_CHG_INTR */
		wr(usb.mac, U3D_USB20_LPM_PARAMETER, LPM_BESL_PARAM);
		usb_setbits(usb.mac, U3D_POWER_MANAGEMENT, LPM_STALL_BITS);
		if ((rd(usb.mac, U3D_EP0CSR) & EP0_MAXPKTSZ_MSK) != USB_EP0_MAX_PACKET)
			usb_ep0_arm(0);
	}
}

static void __attribute__((noinline))
usb_diag_snapshot(void)
{
	usb_diag_cfg = usb.configured;
	usb_diag_csr |= rd(usb.mac, U3D_EP0CSR);
	usb_diag_dc = rd(usb.mac, U3D_DEVICE_CONF);
}

static void
usb_poll_events(void)
{

	usb_diag_csr |= rd(usb.mac, U3D_EP0CSR);
	uint32_t rx0 = rd(usb.mac, U3D_RXCOUNT0);
	if (rx0 > usb_diag_rx)
		usb_diag_rx = rx0;
	usb_poll_link();
	usb_ep0_poll();
	usb_diag_snapshot();
}

static int
usb_interrupt_enable(void)
{
	if (yukino_gic_mask_spi(USB_GIC_INTID)) {
		printf("USB: gic %u\n", USB_GIC_INTID);
		usb_diag_set(31U, -1);
		return -1;
	}
	wr(usb.mac, U3D_EPIESR, EP0ISR | (1U << 16));
	wr(usb.mac, U3D_LV1IESR, ~0U);
	wr(usb.mac, U3D_COMMON_USB_INTR_ENABLE, 0x3bfU);
	wr(usb.mac, U3D_DEV_LINK_INTR_ENABLE, 1U);
	if ((rd(usb.mac, U3D_LV1IER) & USB_POLL_LV1_MASK) != USB_POLL_LV1_MASK ||
	    (rd(usb.mac, U3D_COMMON_USB_INTR_ENABLE) & 0x3bfU) != 0x3bfU ||
	    !(rd(usb.mac, U3D_DEV_LINK_INTR_ENABLE) & 1U)) {
		usb_diag_set(32U, -2);
		return -1;
	}
	return 0;
}

static void
usb_phy_hs_slew_cal(void)
{
	uint32_t fm_out = 0, calib = 4;

	usb_setbits(usb.phy, PHY_USBPHYACR5, PHY_PA5_HSTX_SRCAL_EN);
	delay(1);
	usb_rmw(usb.phy, PHY_U2FREQ_FMMONR1, 1U << 9, PHY_FM_FRCK_EN);
	usb_rmw(usb.phy, PHY_U2FREQ_FMCR0, 0x0fffffffU, 0x400U | PHY_FM_FREQDET_EN);
	for (unsigned spin = 0; spin < 15U; spin++) {
		delay(1000);
		fm_out = rd(usb.phy, PHY_U2FREQ_VALUE);
		if (fm_out != 0U)
			break;
	}
	usb_clrbits(usb.phy, PHY_U2FREQ_FMCR0, PHY_FM_FREQDET_EN);
	usb_clrbits(usb.phy, PHY_U2FREQ_FMMONR1, PHY_FM_FRCK_EN);

	if (fm_out)
		calib = (((26U * 28U * 1024U) / fm_out) + 500U) / 1000U;
	if (calib > 7U)
		calib = 7U;
	usb_rmw(usb.phy, PHY_USBPHYACR5, PHY_PA5_HSTX_SRCTRL | PHY_PA5_HSTX_SRCAL_EN,
	    calib << 12);
}

static USB_DATA uint16_t pm_cfg_tbl[7][3] = {
	{0x1c46U, 0x0000U, 0x8000U}, /* LDO_VA09_OP_EN |= SW_OP_EN */
	{0x1c6aU, 0x0000U, 0x8000U}, /* LDO_VA12_OP_EN |= SW_OP_EN */
	{0x204eU, 0x0f00U, 0x0300U}, /* VA09_VOSEL (VRF18_ELR_3) = 0.9V (3) */
	{0x1fc0U, 0x0f00U, 0x0600U}, /* VA12_VOSEL (VFE28_ELR_4) = 1.2V (6) */
	{0x1c40U, 0x0002U, 0x0001U}, /* LDO_VA09_CON0: LP=0, EN=1 */
	{0x1c64U, 0x0002U, 0x0001U}, /* LDO_VA12_CON0: LP=0, EN=1 */
	{0x1d08U, 0x0002U, 0x0001U}, /* LDO_VUSB_CON0: LP=0, EN_0=1 */
};
static USB_DATA uint16_t rst_clr_regs[6] = {
	U3D_LV1IECR, U3D_EPIECR, U3D_EPISR, U3D_COMMON_USB_INTR, U3D_DEV_LINK_INTR, U3D_QISAR0
};
static USB_DATA uint32_t phy_rec_tbl[10][3] = {
	{PHY_V2_U3_PHYA_REG1, 0U, 1U << 29},
	{PHY_U2PHYDTM0, (3U << 30) | PHY_DTM0_FORCE_UART | PHY_DTM0_FORCE_DATAIN |
	    PHY_DTM0_FORCE_DM_PD | PHY_DTM0_FORCE_DP_PD | PHY_DTM0_FORCE_XCVRSEL |
	    PHY_DTM0_FORCE_SUSPEND | PHY_DTM0_FORCE_TERMSEL | PHY_DTM0_DATAIN |
	    PHY_DTM0_DM_PD | PHY_DTM0_DP_PD | PHY_DTM0_XCVRSEL | PHY_DTM0_TERMSEL, 0U},
	{PHY_U2PHYDTM1, 1U << 16, 0U},
	{PHY_USBPHYACR0, 0U, (1U << 5) | (1U << 0)},
	{PHY_USBPHYACR2, 0U, 0U},
	{PHY_USBPHYACR4, 0x3U << 16, 1U << 18},
	{PHY_USBPHYACR5, 3U << 10, 0U}, /* clear HS_100U_U3_EN(11) & GBIAS_ENB(10) */
	{PHY_U2PHYACR4, 0x30300U, 1U << 18},
	{PHY_USBPHYACR1, (0x1fU << 19) | (0x7U << 12) | (0x7U << 8),
	    (0x1eU << 19) | (4U << 12) | (4U << 8)},
	{PHY_USBPHYACR6, (0x3U << 30) | (0xfU << 4) | (1U << 23),
	    (1U << 30) | (7U << 4) | (1U << 20)},
};

static uint32_t __attribute__((noinline))
usb_pmic_enable_ldos(void)
{
	uint32_t err = 0;
	uint16_t v = 0, m09 = 0, m12 = 0;
	/* Unlock MT6359_TOP_TMA_KEY (0x3a8) so VRF18_ELR_3 (0x204e = VA09 VOSEL) accepts writes. */
	err |= (uint32_t)(yukino_pwrap_write16(0x03a8U, 0x9ca6U) != 0);
	for (unsigned i = 0; i < 7U; i++) {
		uint16_t a = pm_cfg_tbl[i][0], clr = pm_cfg_tbl[i][1], set = pm_cfg_tbl[i][2];
		uint16_t nv;
		if (yukino_pwrap_read16(a, &v) ||
		    yukino_pwrap_write16(a, (nv = (uint16_t)((v & ~clr) | set))) ||
		    yukino_pwrap_read16(a, &v))
			err |= 1U;
		else if (((v ^ nv) & (clr | set)) != 0U)
			err |= 2U;
	}
	err |= (uint32_t)(yukino_pwrap_write16(0x03a8U, 0U) != 0);
	for (unsigned pw_try = 0; pw_try < 50U; pw_try++) {
		if (yukino_pwrap_read16(0x1c44U, &m09) ||
		    yukino_pwrap_read16(0x1c68U, &m12))
			return err | 1U;
		if ((m09 & 0x3U) == 0x3U && (m12 & 0x3U) == 0x3U)
			return err;
		delay(100);
	}
	return err | 4U;
}

static int
usb_hw_start(uint32_t max_stage)
{

	/* Stage 20: UNIVPLL check/enable, topckgen USB mux + PDN, infracfg_ao CG2. */
	usb_diag_step(20U);
	uint32_t ucon0 = rd(usb.apmixed, APMIXED_UNIVPLL_CON0);
	uint32_t ucon3 = rd(usb.apmixed, APMIXED_UNIVPLL_CON3);
	if ((ucon3 & 3U) != 1U || (ucon0 & 0x800001U) != 0x800001U) {
		wr(usb.apmixed, APMIXED_UNIVPLL_CON3, ucon3 | 1U);
		delay(30);
		wr(usb.apmixed, APMIXED_UNIVPLL_CON3, (ucon3 & ~2U) | 1U);
		wr(usb.apmixed, APMIXED_UNIVPLL_CON0, ucon0 | 1U);
		delay(20);
		wr(usb.apmixed, APMIXED_UNIVPLL_CON0, ucon0 | 0x800001U);
		ucon0 = rd(usb.apmixed, APMIXED_UNIVPLL_CON0);
		ucon3 = rd(usb.apmixed, APMIXED_UNIVPLL_CON3);
	}
	wr(usb.topckgen, TOP_CLK_CFG_9_CLR, 1U << 31);
	wr(usb.topckgen, TOP_CLK_CFG_10_CLR, 1U << 7);
	uint32_t upd_mask =
	    (((rd(usb.topckgen, TOP_CLK_CFG_9) >> 24) & 3U) ? 0U : (1U << 8)) |
	    ((rd(usb.topckgen, TOP_CLK_CFG_10) & 3U) ? 0U : (1U << 9));
	if (upd_mask & (1U << 8))
		wr(usb.topckgen, TOP_CLK_CFG_9_SET, 1U << 24);
	if (upd_mask & (1U << 9))
		wr(usb.topckgen, TOP_CLK_CFG_10_SET, 1U);
	if (upd_mask) {
		wr(usb.topckgen, TOP_CLK_CFG_UPDATE1, upd_mask);
		delay(50);
	}
	uint32_t cg_sta = ~0U;
	for (unsigned cg_try = 0; cg_try < 100U; cg_try++) {
		wr(usb.infracfg_ao, INFRA_CG2_CLR, INFRA_USB_CG_MASK);
		__asm__ volatile("dsb sy" ::: "memory");
		cg_sta = rd(usb.infracfg_ao, INFRA_CG2_STA);
		if ((cg_sta & INFRA_USB_CG_MASK) == 0U)
			break;
		delay(10);
	}
	if ((cg_sta & INFRA_USB_CG_MASK) != 0U) {
		printf("USB: cg2 %x\n", cg_sta);
		usb_diag_set(20U, -1);
		return -1;
	}
	delay(250);

	/* Stage 21: MT6359P VA09(0.9V) + VA12(1.2V) LDO power-on, then IPPC config. */
	usb_diag_step(21U);
	(void)usb_pmic_enable_ldos();
	usb_pulse(usb.ippc, IPPC_PW_CTRL0, IPPC_IP_SW_RST, 10U);
	usb_pulse(usb.ippc, IPPC_DEV_RST_CTRL, IPPC_DEV_SW_RST, 10U);
	usb_clrbits(usb.ippc, IPPC_PW_CTRL2, IPPC_DEV_PDN);
	usb_rmw(usb.ippc, IPPC_U2_CTRL0,
	    IPPC_U2_DIS | IPPC_U2_PDN | IPPC_U2_HOST,
	    IPPC_U2_OTG_SEL | IPPC_U2_FORCE_IDDIG | IPPC_U2_RG_IDDIG);
	/* lk_main.bin mu3d_hal_ssusb_en (0x5958e): enable IPPC ref clock gate bits before clock check. */
	usb_setbits(usb.ippc, IPPC_REF_CK_CTRL, 0xfU);

	/* Stage 22: MT6893 T-PHY recover + IPPC_PW_STS1/2 verify (exact pearl5_65 sequence). */
	usb_diag_step(22U);
	for (unsigned ri = 0; ri < 10U; ri++) {
		usb_rmw(usb.phy, phy_rec_tbl[ri][0], phy_rec_tbl[ri][1], phy_rec_tbl[ri][2]);
		if (ri == 0U)
			delay(250);
	}
	delay(800);
	usb_rmw(usb.phy, PHY_U2PHYDTM1, PHY_DTM1_SESSEND,
	    PHY_DTM1_FORCE_VBUSVALID | PHY_DTM1_FORCE_BVALID |
	    PHY_DTM1_FORCE_AVALID | PHY_DTM1_FORCE_SESSEND |
	    PHY_DTM1_FORCE_IDDIG | PHY_DTM1_RG_IDDIG |
	    PHY_DTM1_VBUSVALID | PHY_DTM1_BVALID | PHY_DTM1_AVALID);

	uint32_t sts1 = 0, sts2 = 0;
	unsigned retry;
	for (retry = 0; retry < 1000; retry++) {
		sts1 = rd(usb.ippc, IPPC_PW_STS1);
		sts2 = rd(usb.ippc, IPPC_PW_STS2);
		if (sts1 != UINT32_MAX && sts2 != UINT32_MAX &&
		    (sts1 & IPPC_STS1_USB_CLOCKS) == IPPC_STS1_USB_CLOCKS &&
		    (sts2 & IPPC_STS2_USB2_MAC))
			break;
		delay(100);
	}
	usb_diag_sts1 = sts1;
	usb_diag_sts2 = sts2;
	if (retry == 1000) {
		printf("USB: ippc %x/%x\n", sts1, sts2);
		usb_diag_set(22U, -2);
		return -1;
	}

	/* Stage 23: slew cal + MAC register reset without IRQ or SOFTCONN pull-up. */
	usb_diag_step(23U);
	usb_clrbits(usb.mac, U3D_USB3_CONFIG, 1U);
	for (unsigned ri = 0; ri < 6U; ri++)
		wr(usb.mac, rst_clr_regs[ri], ~0U);
	wr(usb.mac, U3D_DEVICE_CONF, 0);

	usb.hw_version = (rd(usb.ippc, IPPC_HW_SUB_ID) >> 16) & 0xffff;
	usb.gen2cp = usb.hw_version >= 0x1003;
	usb_setbits(usb.mac, U3D_QCR0, QMU_CS16B_EN);
	if (usb.gen2cp)
		wr(usb.mac, U3D_QFCR, ~0U);
	usb_clrbits(usb.mac, U3D_MISC_CTRL, MISC_VBUS_ON | MISC_VBUS_FRC_EN);
	/* Clear SOFT_CONN(6) & LPM_MODE[9:8]; set SUSPENDM_ENABLE(0), LPM_HRWE(10) + HS. */
	usb_rmw(usb.mac, U3D_POWER_MANAGEMENT,
	    (3U << 8) | (1U << 6) | (1U << 5),
	    (1U << 10) | LPM_STALL_BITS | 1U | (usb_high_speed ? (1U << 5) : 0U));
	usb_phy_hs_slew_cal();
	wr(usb.mac, U3D_USB2_TEST_MODE, 0);
	usb_clrbits(usb.mac, U3D_LINK_RESET_INFO, 0xf0000U);

	wr(usb.mac, U3D_USB20_LPM_PARAMETER, LPM_BESL_PARAM);
	usb_ep0_arm(1);
	usb.u3_ip = (rd(usb.ippc, IPPC_DEV_CAP) & 0xff) != 0;

	/* Clear IPPC_U2_OTG_SEL before MISC_VBUS_FRC_EN|VBUS_ON so device attach/reset triggers. */
	usb_clrbits(usb.ippc, IPPC_U2_CTRL0, IPPC_U2_OTG_SEL);
	wr(usb.mac, U3D_MISC_CTRL, MISC_VBUS_FRC_EN | MISC_VBUS_ON);
	usb_setbits(usb.mac, U3D_DEVICE_CONTROL, DC_SESSION);

	usb_diag_set(2U, 0);
	if (max_stage < 3U)
		return 0;

	/* Stage 3: mask GIC SPI and enable MAC interrupt bits (no connect pull-up yet). */
	usb_diag_step(30U);
	if (usb_interrupt_enable())
		return -1;
	usb_diag_set(3U, 0);
	if (max_stage < 4U)
		return 0;

	/* Stage 4: assert U3D_POWER_MANAGEMENT connect pull-up & begin CDC-ACM. */
	usb_diag_step(40U);
	/* Restore SOFT_CONN(6) | SUSPENDM_ENABLE(0) so p reaches 0x64f1 as in 5_65. */
	usb_setbits(usb.mac, U3D_POWER_MANAGEMENT, (1U << 6) | (1U << 0));
	usb_diag_snapshot();
	usb_diag_set(4U, 0);
	printf("pearl_usb: CDC-ACM ready (hs=%d)\n", usb_high_speed);
	printf("pearl_usb: %s\n", chopin_desktop_log());
	chopin_print_diag_summary();
	return 0;
}

static int
usb_map_registers(void)
{
	vm_offset_t page = ml_io_map(USB_MMIO_PAGE_PA, USB_MMIO_PAGE_SIZE);
	if (!page)
		return -1;
	usb.mac = (volatile uint32_t *)(page + USB_MAC_PA - USB_MMIO_PAGE_PA);
	usb.ippc = (volatile uint32_t *)(page + USB_IPPC_PA - USB_MMIO_PAGE_PA);
	usb.phy = (volatile uint32_t *)ml_io_map(USB_PHY_PA, USB_PHY_SIZE);
	usb.topckgen = (volatile uint32_t *)ml_io_map(USB_TOPCKGEN_PA, 0x2000UL);
	usb.apmixed = (volatile uint32_t *)ml_io_map(USB_APMIXED_PA, USB_APMIXED_SIZE);
	usb.infracfg_ao = usb.topckgen + 0x400U;
	return (usb.phy && usb.topckgen && usb.apmixed) ? 0 : -1;
}

static void
usb_poll_thread(__unused void *arg, __unused wait_result_t wr_unused)
{
	thread_t log_thr;

	/* Delay before touching MMIO/DMA/clocks so display & iOS UI reach desktop first. */
	for (uint32_t rem = usb_boot_delay_sec; rem > 0U; --rem) {
		usb_diag_set(0U, (int32_t)rem);
		usb_sleep_us(1000000U);
	}

	/* Stage 1: MMIO mapping + contiguous DMA window + physical translation only. */
	usb_diag_step(10U);
	uint32_t fail_st = 10U;
	int32_t fail_err = -1;
	if (usb_map_registers())
		goto fail;

	usb_diag_step(11U);
	kern_return_t kr = kmem_alloc_contig(kernel_map, (vm_offset_t *)&usb.dma,
	    DMA_SIZE, PAGE_MASK, 0, 0, KMA_DATA | KMA_ZERO | KMA_PERMANENT,
	    VM_KERN_MEMORY_IOKIT);
	if (kr != KERN_SUCCESS) {
		fail_st = 11U;
		fail_err = -(int32_t)kr;
		goto fail;
	}

	usb_diag_step(12U);
	ppnum_t pn = pmap_find_phys(kernel_pmap, (addr64_t)usb.dma);
	if (!pn) {
		fail_st = 12U;
		goto fail;
	}
	usb.dma_pa = ptoa_64(pn);
	if ((usb.dma_pa + DMA_SIZE) >> 36) {
		fail_st = 12U;
		fail_err = -2;
	fail:
		usb_diag_set(fail_st, fail_err);
		goto out;
	}

	usb.gpd = (struct qmu_gpd *)usb.dma;
	usb.gpd_pa = usb.dma_pa;
	usb.txbuf = usb.dma + 0x1000;
	usb.txbuf_pa = usb.dma_pa + 0x1000;
	rx_gpd = (struct qmu_gpd *)(usb.dma + 0x3000);
	rx_gpd_pa = usb.dma_pa + 0x3000;
	rxbuf = usb.dma + 0x4000;
	rxbuf_pa = usb.dma_pa + 0x4000;

	usb_ep0_abort();
	usb_diag_set(1U, 0);

	if (usb_diag_mode < 2U)
		goto out;

	usb_sleep_us(50000U);
	if (usb_hw_start(usb_diag_mode)) {
		yukino_ui_wifi("USB err");
		goto out;
	}

	if (usb_diag_mode < 4U) {
	out:
		thread_terminate_self();
		return;
	}

	yukino_usb_register_cdev();
	if (kernel_thread_start(usb_log_thread, NULL, &log_thr) == KERN_SUCCESS)
		thread_deallocate(log_thr);

	unsigned fast_polls = 0;
	uint32_t last_state = EP0_SETUP, last_setup = 0;
	for (;;) {
		lck_mtx_lock(&usb_control_lock);
		usb_poll_events();
		if (usb.ep0_state != last_state || usb.setup_count != last_setup) {
			last_state = usb.ep0_state;
			last_setup = usb.setup_count;
			if (usb.ep0_state != EP0_SETUP)
				fast_polls = 64;
		}
		if ((usb.last_common & 0x4U) || (usb.last_link & 1U))
			fast_polls = 240;
		lck_mtx_unlock(&usb_control_lock);
		unsigned wait_us = fast_polls ? USB_EP0_ACTIVE_POLL_US : USB_EP0_IDLE_POLL_US;
		if (fast_polls)
			--fast_polls;
		usb_sleep_us(wait_us);
	}
}

void
pearl_usb_probe(void)
{
	uint32_t mode = 0;
	thread_t thread;

	if (usb_started)
		return;
	usb_started = TRUE;
	PE_parse_boot_argn("yukino-usb", &mode, sizeof(mode));
	if (!mode)
		return;
	if (mode > 4U)
		mode = 4U;

	if (!usb_console_ring) {
		vm_offset_t ring_va = 0;
		if (kmem_alloc(kernel_map, &ring_va, USB_CONSOLE_RING_SIZE,
		    KMA_DATA | KMA_ZERO | KMA_PERMANENT,
		    VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS) {
			usb_console_ring = (char *)ring_va;
			__asm__ volatile("dmb ishst" ::: "memory");
			usb_console_armed = 1;
			__asm__ volatile("dmb ishst" ::: "memory");
		}
	}

	int hs = 0;
	PE_parse_boot_argn("yukino-usb-hs", &hs, sizeof(hs));
	if (!hs)
		PE_parse_boot_argn("-usb-highspeed", &hs, sizeof(hs));
	usb_high_speed = (hs != 0);

	uint32_t delay_s = 22U;
	PE_parse_boot_argn("yukino-usb-delay", &delay_s, sizeof(delay_s));
	if (delay_s > 60U)
		delay_s = 60U;
	usb_boot_delay_sec = delay_s;

	usb_diag_mode = mode;
	usb_diag_set(0U, (int32_t)delay_s);

	if (kernel_thread_start(usb_poll_thread, NULL, &thread) == KERN_SUCCESS)
		thread_deallocate(thread);
	else {
		usb_diag_set(13U, -1);
	}
}

#pragma clang attribute pop
