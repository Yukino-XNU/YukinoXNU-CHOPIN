SOC_VENDOR := mediatek
SOC := MT6985
DEVICE_ALIASES := corot
PLATFORM_CONFIG := platform/$(SOC_VENDOR)/$(SOC)/platform.mk
include $(PLATFORM_CONFIG)
DEVICE_DIAGNOSTICS := ramoops ramoops-watchdog ramoops-display
XNU_BOOTSTRAP_DIAGNOSTIC := ramoops-display
# Device boot policy; shared feature flags live in build/xnu.mk.
XNU_CPU_COUNT := 8
# Full boot_b partition readback in the corot capture, not a generic SoC limit.
BOOT_PARTITION_SIZE := 67108864
# Device-only source files and dependencies belong here as they are implemented.
APPLICATION_MODULES := runtime fdt memory entropy pstore log cpu font simplefb memu spmi xnu
DEVICE_SOURCES := devices/mediatek/xiaomi-corot/memory_map.c devices/mediatek/xiaomi-corot/framebuffer.c devices/mediatek/xiaomi-corot/input.c
DEVICE_SOURCES += devices/mediatek/xiaomi-corot/touch.c
DEVICE_SOURCES += devices/mediatek/xiaomi-corot/power.c
DEVICE_SOURCES += devices/mediatek/xiaomi-corot/wifi.c

# Explicit destructive HFS-root test profile only; normal/probe builds ignore it.
XNU_UFS_ROOT_PARTITION := userdata
# Xiaomi display specification: 1220 x 2712, 446 pixels per inch.
DISPLAY_DPI := 446

XNU_NATIVE_SUPPORTED := 1
XNU_DEVICE_SOURCES := \
    devices/mediatek/xiaomi-corot/xnu_touch.c \
    devices/mediatek/xiaomi-corot/xnu_buttons.c \
    devices/mediatek/xiaomi-corot/xnu_power.c \
    devices/mediatek/xiaomi-corot/xnu_wifi.c

XNU_DEVICE_SOURCES += \
    application/touch/goodix.c \
    application/power/bq28z610.c \
    application/power/mt6375.c \
    application/power/kernel_battery.cpp \
    application/wifi/power.c \
    application/wifi/rom.c \
    application/wifi/command.c \
    application/wifi/wfdma.c \
    application/wifi/kernel_dma.c \
    application/wifi/runtime.c \
    application/wifi/ios.c \
    application/wifi/scan.c \
    application/wifi/station.c \
    application/wifi/station_wire.c \
    application/wifi/station_crypto.c \
    application/wifi/kernel_network.cpp \
    application/wifi/nvram.c \
    application/wifi/firmware.c \
    application/wifi/bundle.c \
    application/wifi/mt6639.c \
    application/wifi/kernel_wifi.cpp
