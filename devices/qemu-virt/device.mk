SOC_VENDOR := qemu
SOC := virt
PLATFORM_CONFIG := platform/$(SOC_VENDOR)/$(SOC)/platform.mk
include $(PLATFORM_CONFIG)
DEVICE_EMULATOR := 1
APPLICATION_MODULES := runtime fdt memory entropy pstore log cpu font simplefb memu xnu
DEVICE_SOURCES := devices/qemu-virt/memory_map.c devices/qemu-virt/framebuffer.c devices/qemu-virt/input.c
