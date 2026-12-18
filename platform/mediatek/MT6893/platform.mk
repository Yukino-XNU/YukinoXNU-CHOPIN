# MediaTek MT6893 platform family.
#
# The chopin handset reports its part number as MT6891 (ro.soc.model, and the
# device tree model string "MT6891Z/CZA") while its bootloader device tree
# identifies the platform as "mediatek,MT6893".  MT6893 is therefore the
# platform-family name used for this directory, and the FDT compatible string
# must stay exactly "mediatek,MT6893" (upper case).
#
# Every address used by early.c was read from this device's own live FDT on
# 2026-11-24 (evidence/chopin-m5-2026-11-24/) and is not copied from MT6985.
PLATFORM_SOURCES := platform/mediatek/MT6893/early.c
PLATFORM_SOURCES += platform/mediatek/MT6893/bootinfo.c
# UART/TOPRGU/TRNG helpers.  Compiled but never called: every caller
# stays disabled until the hardware path is verified on the device.
PLATFORM_SOURCES += platform/mediatek/MT6893/diagnostics.c
PLATFORM_INCLUDES := platform/mediatek/MT6893/include
PLATFORM_FLAGS += -DLK_CHOPIN_NATIVE_XNU -DLK_CHOPIN_ENTRY_CAPTURE
# Persistent boot log on the formal path; intentionally not a terminal/display feature.
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG
ifeq ($(QEMU_SCENARIO),xnu)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_AFFINITY -DLK_CHOPIN_QEMU_INPUT
endif
PLATFORM_SOURCES += platform/mediatek/MT6893/xnu_chopin.c
PLATFORM_SOURCES += platform/mediatek/MT6893/gic_runtime.c
PLATFORM_SOURCES += platform/mediatek/MT6893/chopin_keys.c
PLATFORM_SOURCES += platform/mediatek/MT6893/entropy.c
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S platform/mediatek/MT6893/diag_record.c

# GIC INTID of the EL1 virtual timer PPI.  Live FDT arm,armv8-timer says
# <0x01 0x0b 0x04> for the virtual timer, i.e. PPI 11 => INTID 11 + 16 = 27.
# The running kernel agrees: /proc/interrupts shows "GICv3 27 arch_timer".
PLATFORM_VIRTUAL_TIMER_IRQ := 27

# Deliberately unset in this skeleton:
#   PLATFORM_FLAGS = -DLK_PLATFORM_SECURE_RNG  (no verified entropy ABI)
#   BOOT_KERNEL_COMPRESSION                    (boot image compression not yet
#                                               evidenced; packaging is an M8 task)

# Isolated `chopin-boot` diagnostic build.  The default build is unaffected:
# these sources and flags exist only when DIAGNOSTIC=chopin-boot is requested.
# Diagnostic variants that keep the entry-state recorder and the diagnostic
# info logs: the dedicated entry build and the ramoops persistent-console build.
ifneq ($(filter $(DIAGNOSTIC),chopin-boot ramoops ramoops-display ramoops-watchdog),)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_WATCHDOG
PLATFORM_SOURCES += platform/mediatek/MT6893/watchdog.c
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S
PLATFORM_SOURCES += platform/mediatek/MT6893/diag_record.c
PLATFORM_SOURCES += platform/mediatek/MT6893/diag_report.c
PLATFORM_SOURCES += platform/mediatek/MT6893/diag_uart_logic.c
PLATFORM_SOURCES += platform/mediatek/MT6893/uart_hw.c
PLATFORM_FLAGS += -DLK_CHOPIN_ENTRY_DIAGNOSTIC
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_PMSG -DLK_CHOPIN_DIAGNOSTIC_INFO
# QEMU-only variant: the same diagnostic build, but the UART backend targets the
# QEMU virt PL011 so the real diagnostic path can be exercised under emulation.
ifeq ($(CHOPIN_DIAG_QEMU),1)
PLATFORM_FLAGS += -DLK_CHOPIN_DIAG_QEMU
endif
endif

# Unique diagnostic build tag (source commit, plus -dirty when the worktree has
# uncommitted changes).  Printed by the entry report and carried inside the
# image, so a recovered log can be tied to the exact build.
GIT_TAG := $(shell git rev-parse --short HEAD 2>/dev/null || echo unknown)$(shell git diff --quiet 2>/dev/null || echo -dirty)
PLATFORM_FLAGS += -DLK_CHOPIN_BUILD_TAG='"$(GIT_TAG)"'

# MT6893 read-only scanout decoder: only needed by the display-handoff
# diagnostic variant.
ifeq ($(DIAGNOSTIC),ramoops-display)
PLATFORM_SOURCES += platform/mediatek/MT6893/display.c
endif

# QEMU-only fault injection: after the persistent console is ready, one
# deliberate data abort proves the exception path is recorded.  Never enabled
# for device images.
ifeq ($(CHOPIN_FAULT_TEST),1)
PLATFORM_FLAGS += -DLK_CHOPIN_FAULT_SELFTEST
endif

# QEMU-only fault scenarios for the runtime diagnostic loop.
ifeq ($(QEMU_SCENARIO),fdt-null)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FDT_NULL
endif
ifeq ($(QEMU_SCENARIO),fdt-bad-magic)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FDT_BAD_MAGIC
endif
ifeq ($(QEMU_SCENARIO),fdt-bad-total)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FDT_BAD_TOTAL
endif
ifeq ($(QEMU_SCENARIO),pstore-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_PSTORE_FAIL
endif

# QEMU full-simulation scenario: simulated TOPRGU registers (real CNTPCT timer)
# and a simulated dual-pipeline display, used to validate the whole runtime
# chain without any real device MMIO.
ifeq ($(QEMU_SCENARIO),full-sim)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_SIM -DLK_CHOPIN_QEMU_DISPLAY_SIM
endif

ifeq ($(QEMU_SCENARIO),wdt-sim)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_SIM
endif

# QEMU runtime: PMSG test scenarios.
ifeq ($(QEMU_SCENARIO),pmsg-console-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_PSTORE_FAIL -DLK_CHOPIN_QEMU_WDT_SIM
endif
ifeq ($(QEMU_SCENARIO),pmsg-fault)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_SIM
endif

# Minimal diagnostic variant: entry + FDT/memory + console/PMSG + scratch replay,
# no display/watchdog/UART/GIC/TRNG/USB/UFS/log-store/XNU access.
ifeq ($(DIAGNOSTIC),ramoops-pmsg-minimal)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif

ifeq ($(QEMU_SCENARIO),pmsg-minimal-console-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_PSTORE_FAIL
endif
ifeq ($(QEMU_SCENARIO),pmsg-minimal-pmsg-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_PMSG_FAIL
endif
ifeq ($(QEMU_SCENARIO),pmsg-minimal-both-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_PSTORE_FAIL -DLK_CHOPIN_QEMU_PMSG_FAIL
endif

# Minimal framebuffer probe variant: same exclusions as ramoops-pmsg-minimal,
# plus one bounded Frame2 checkerboard write and console status record.
ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-minimal)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC -DLK_M14_TEXT_CONSOLE
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif

# QEMU-only fix1 fault scenarios.
ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-wdtprobe)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M17_WDT_READONLY
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/wdt_probe.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif

ifeq ($(QEMU_SCENARIO),fb-write-begin-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FB_WRITE_BEGIN_FAIL
endif
ifeq ($(QEMU_SCENARIO),fb-fault)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FB_FAULT
endif
ifeq ($(QEMU_SCENARIO),fb-bad-sctlr)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FB_BAD_SCTLR
endif

# M10c QEMU-only terminal-path fault scenarios.
ifeq ($(QEMU_SCENARIO),term-pmsg-not-ready)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_PMSG_READY_FAIL
endif
ifeq ($(QEMU_SCENARIO),term-write-done-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FB_WRITE_DONE_FAIL
endif
ifeq ($(QEMU_SCENARIO),term-readback-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_FB_READBACK_FAIL
endif

ifeq ($(QEMU_SCENARIO),wdtprobe-sim)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM
endif
ifeq ($(QEMU_SCENARIO),wdtprobe-fault-mode)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_FAULT_MODE
endif
ifeq ($(QEMU_SCENARIO),wdtprobe-fault-length)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_FAULT_LENGTH
endif
ifeq ($(QEMU_SCENARIO),wdtprobe-fault-status)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_FAULT_STATUS
endif
ifeq ($(QEMU_SCENARIO),wdtprobe-begin-fail)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_BEGIN_FAIL
endif

ifeq ($(QEMU_SCENARIO),m20-renew-selftest)
PLATFORM_FLAGS += -DLK_M20_QEMU_SELFTEST -DLK_CHOPIN_QEMU_WDT_PROBE_SIM
PLATFORM_SOURCES += platform/mediatek/MT6893/wdt_renew.c
endif

ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-wdtprobe-oneshot)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M17_WDT_READONLY -DLK_M20D_ONESHOT
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/wdt_probe.c \
	platform/mediatek/MT6893/wdt_renew.c \
	platform/mediatek/MT6893/wdt_oneshot.c \
	platform/mediatek/MT6893/wdt_observe.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif
ifeq ($(QEMU_SCENARIO),wdt-oneshot-str-abort)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_STR_ABORT
endif

ifeq ($(QEMU_SCENARIO),wdt-oneshot-sim-normal)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SHORT
endif

ifeq ($(QEMU_SCENARIO),keyauth-selftest)
PLATFORM_FLAGS += -DLK_M20F_QEMU_SELFTEST
PLATFORM_SOURCES += platform/mediatek/MT6893/keyauth.c
endif

ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-keyprobe)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M20G_KEYPAD
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/keyprobe.c \
	platform/mediatek/MT6893/chopin_keys.c \
	platform/mediatek/MT6893/keyauth.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif

ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-keyauth-wdt)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M20G_KEYPAD -DLK_M20H_KEYAUTH_WDT -DLK_M20J_KEY_GATED_WDT
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/keyprobe.c \
	platform/mediatek/MT6893/chopin_keys.c \
	platform/mediatek/MT6893/keyauth.c \
	platform/mediatek/MT6893/wdt_oneshot.c \
	platform/mediatek/MT6893/wdt_observe.c \
	platform/mediatek/MT6893/wdt_renew.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif
ifeq ($(QEMU_SCENARIO),keyauth-wdt-selftest)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_KEYPAD_SIM -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SHORT -DLK_M20J_KEY_GATED_WDT
endif

ifeq ($(QEMU_SCENARIO),keyauth-wdt-nokey)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_KEYPAD_SIM -DLK_CHOPIN_QEMU_KEYPAD_NOKEY -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SHORT -DLK_M20J_KEY_GATED_WDT
endif

ifeq ($(QEMU_SCENARIO),keyauth-wdt-equal)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_KEYPAD_SIM -DLK_CHOPIN_QEMU_WDT_PROBE_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SIM -DLK_CHOPIN_QEMU_WDT_ONESHOT_SHORT -DLK_M20J_KEY_GATED_WDT -DLK_CHOPIN_QEMU_WDT_OBS_EQUAL
endif

ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-keyauth-wdt-service)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M20G_KEYPAD -DLK_M20H_KEYAUTH_WDT \
	-DLK_M20J_KEY_GATED_WDT -DLK_M20L_WDT_SERVICE
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/keyprobe.c \
	platform/mediatek/MT6893/chopin_keys.c \
	platform/mediatek/MT6893/keyauth.c \
	platform/mediatek/MT6893/wdt_service.c \
	platform/mediatek/MT6893/wdt_renew.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif
ifeq ($(QEMU_SCENARIO),keyauth-wdt-service)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_KEYPAD_SIM -DLK_CHOPIN_QEMU_WDT_SERVICE_SIM -DLK_M20J_KEY_GATED_WDT
endif

ifeq ($(QEMU_SCENARIO),keyauth-wdt-service-abort)
PLATFORM_FLAGS += -DLK_CHOPIN_QEMU_KEYPAD_SIM -DLK_CHOPIN_QEMU_WDT_SERVICE_SIM -DLK_CHOPIN_QEMU_WDT_SERVICE_ABORT_AT=3 -DLK_M20J_KEY_GATED_WDT
endif

ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-gic-runtime)
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M21_GIC_PROBE
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/gic_probe.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif

ifeq ($(DIAGNOSTIC),ramoops-pmsg-fb-text-gic-hw)
ifneq ($(strip $(QEMU_SCENARIO)$(filter 1,$(CHOPIN_DIAG_QEMU) $(CHOPIN_FAULT_TEST) $(LK_IRQ_TEST) $(LK_RNG_TEST) $(LK_XNU_BOOTSTRAP))),)
$(error M21B device diagnostic does not support simulation, IRQ or XNU flags)
endif
PLATFORM_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS -DLK_DIAGNOSTIC_PMSG \
	-DLK_CHOPIN_ENTRY_DIAGNOSTIC -DLK_CHOPIN_MINIMAL -DLK_CHOPIN_MINIMAL_FB \
	-DLK_CHOPIN_TERMINAL_DIAGNOSTIC -DLK_M12_FB_DIAGNOSTIC \
	-DLK_M14_TEXT_CONSOLE -DLK_M21B_GIC_HW
PLATFORM_SOURCES += platform/mediatek/MT6893/entry_diag.S \
	platform/mediatek/MT6893/terminals.S \
	platform/mediatek/MT6893/gic_hw_probe.c \
	platform/mediatek/MT6893/gic_hw.c \
	platform/mediatek/MT6893/diag_record.c \
	platform/mediatek/MT6893/diag_report.c \
	platform/mediatek/MT6893/diag_uart_logic.c \
	platform/mediatek/MT6893/uart_hw.c
endif
