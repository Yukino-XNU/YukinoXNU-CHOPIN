PLATFORM_SOURCES := platform/mediatek/MT6985/early.c platform/mediatek/MT6985/bootinfo.c
PLATFORM_INCLUDES := platform/mediatek/MT6985/include
PLATFORM_SOURCES += platform/mediatek/MT6985/watchdog.c
ifeq ($(DIAGNOSTIC),ramoops-display)
PLATFORM_SOURCES += platform/mediatek/MT6985/display.c platform/mediatek/MT6985/display_resources.c
endif
BOOT_KERNEL_COMPRESSION := gzip
PLATFORM_SOURCES += platform/mediatek/MT6985/xnu.c
PLATFORM_SOURCES += platform/mediatek/MT6985/keys.c
# MT6985 arm,armv8-timer: virtual PPI 11 => GIC INTID 27 in captured firmware.
PLATFORM_VIRTUAL_TIMER_IRQ := 27
PLATFORM_SOURCES += platform/mediatek/MT6985/entropy.c
PLATFORM_FLAGS += -DLK_PLATFORM_SECURE_RNG
PLATFORM_SOURCES += platform/mediatek/MT6985/ufs_resources.c

XNU_PLATFORM_SOURCES := \
    platform/mediatek/MT6985/ufs.c \
    platform/mediatek/MT6985/xnu_storage.c \
    platform/mediatek/MT6985/include/platform/ufs.h \
    platform/mediatek/MT6985/kernel_i2c.c \
    platform/mediatek/MT6985/pcie.c \
    platform/mediatek/MT6985/include/platform/pcie.h \
    platform/mediatek/MT6985/xnu_console.c \
    platform/mediatek/MT6985/display.c \
    platform/mediatek/MT6985/include/platform/display.h
XNU_SOURCE_MAP += platform/mediatek/MT6985/ufs.c=libkern/yukino/platform_ufs.c \
    platform/mediatek/MT6985/xnu_storage.c=libkern/yukino/platform_xnu_storage.c \
    platform/mediatek/MT6985/pcie.c=libkern/yukino/platform_pcie.c \
    platform/mediatek/MT6985/xnu_console.c=osfmk/arm64/yukino_display.c

XNU_PLATFORM_SOURCES += \
    application/spi/mediatek.c \
    application/spmi/pmif.c \
    application/spmi/kernel_pmif.c \
    application/i2c/mediatek.c \
    application/gpio/mediatek.c \
    application/pcie/mediatek_gen3.c
