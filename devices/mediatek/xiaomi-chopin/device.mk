SOC_VENDOR := mediatek
SOC := MT6893
DEVICE_ALIASES := chopin
PLATFORM_CONFIG := platform/$(SOC_VENDOR)/$(SOC)/platform.mk
include $(PLATFORM_CONFIG)

# M6/M7 skeleton: no diagnostic variant is enabled yet.  Each candidate output
# channel (8250 UART, MTK videolfb handoff, ramoops persistent console) still
# lacks evidence that the LK stage may use it on this handset, so only
# DIAGNOSTIC=none is buildable.  Enabling one of these is an M8/M9 step that
# needs a verified channel, not a build flag.
# Evidence status: build + host tests + QEMU runs exist; no device
# verification yet.  Remove or re-label once the maintainer rules on
# how unverified diagnostic variants should be declared.
DEVICE_DIAGNOSTICS := chopin-boot ramoops ramoops-display ramoops-watchdog ramoops-pmsg-minimal ramoops-pmsg-fb-minimal ramoops-pmsg-fb-text-wdtprobe ramoops-pmsg-fb-text-wdtprobe-oneshot ramoops-pmsg-fb-text-keyprobe ramoops-pmsg-fb-text-keyauth-wdt ramoops-pmsg-fb-text-keyauth-wdt-service ramoops-pmsg-fb-text-gic-runtime ramoops-pmsg-fb-text-gic-hw

# The same module list the other phone target uses; each module's generic code
# is already exercised by the official corot and qemu-virt builds.
APPLICATION_MODULES := runtime fdt memory entropy pstore log cpu font simplefb memu xnu

DEVICE_SOURCES := devices/mediatek/xiaomi-chopin/memory_map.c
DEVICE_SOURCES += devices/mediatek/xiaomi-chopin/framebuffer.c
DEVICE_SOURCES += devices/mediatek/xiaomi-chopin/input.c
DEVICE_SOURCES += devices/mediatek/xiaomi-chopin/pstore.c

# Both Android boot slots are 134217728 bytes on this handset (partition table
# read from the running device on 2026-11-24; not a corot-derived constant).
BOOT_PARTITION_SIZE := 134217728

# Deliberately NOT set in the skeleton:
#   XNU_NATIVE_SUPPORTED   - XNU handoff is disabled until the M8/M9 evidence
#                            gates are met (storage window, entropy, SMP).
#   XNU_CPU_COUNT          - only needed once a payload can actually be built.
#   DISPLAY_DPI            - panel datasheet not captured yet; the runtime
#                            connector reports 1080x2400 but DPI is unverified.
#   XNU_UFS_ROOT_PARTITION - storage/root bring-up is out of scope for M6/M7.

# M23B minimal native XNU profile: generic ARM64 XNU, no MT6893 hardware adapters yet.
XNU_NATIVE_SUPPORTED := 1
XNU_CPU_COUNT := 8
XNU_PLATFORM_SOURCES := platform/mediatek/MT6893/yukino_display_chopin.c platform/mediatek/MT6893/yukino_platform_chopin_stub.c platform/mediatek/MT6893/ufs.c platform/mediatek/MT6893/xnu_storage.c platform/mediatek/MT6893/kernel_i2c.c platform/mediatek/MT6893/connsys_probe.c platform/mediatek/MT6893/mali_probe.c
XNU_DEVICE_SOURCES := devices/mediatek/xiaomi-chopin/pearl_usb.c application/power/bq28z610.c application/power/mt6360.c application/power/kernel_battery.cpp devices/mediatek/xiaomi-chopin/xnu_power.c application/wifi/ios.c application/wifi/station_crypto.c application/wifi/kernel_network.cpp devices/mediatek/xiaomi-chopin/kernel_wifi_chopin.cpp application/xnu/kernel_mali.cpp \
	application/xnu/yukino_mali_el0_blob.c devices/mediatek/xiaomi-chopin/xnu_bluetooth_bridge.c devices/mediatek/xiaomi-chopin/chopin_bluetooth_registry.cpp devices/mediatek/xiaomi-chopin/chopin_backlight.cpp devices/mediatek/xiaomi-chopin/chopin_scp_sensor.c devices/mediatek/xiaomi-chopin/chopin_sensors.cpp
XNU_SOURCE_MAP := platform/mediatek/MT6893/yukino_display_chopin.c=osfmk/arm64/yukino_display.c platform/mediatek/MT6893/yukino_platform_chopin_stub.c=libkern/yukino/platform_chopin_stub.c platform/mediatek/MT6893/ufs.c=libkern/yukino/platform_ufs.c platform/mediatek/MT6893/xnu_storage.c=libkern/yukino/platform_xnu_storage.c devices/mediatek/xiaomi-chopin/pearl_usb.c=bsd/dev/pearl_usb.c

# Redmi Note 10 Pro 5G (chopin) 6.6-inch 2400x1080 panel pixel density.
DISPLAY_DPI := 399
