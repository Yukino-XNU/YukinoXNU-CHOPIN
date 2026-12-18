.DEFAULT_GOAL := all

DEVICE ?= qemu-virt
DIAGNOSTIC ?= none
LK_DEBUG ?= 0
DEVICE_CONFIG ?= $(shell python3 build/config.py --resolve '$(DEVICE)')
ifeq ($(strip $(DEVICE_CONFIG)),)
$(error Select a supported DEVICE with ./build.sh --list)
endif
include $(DEVICE_CONFIG)
ifeq ($(strip $(PLATFORM_CONFIG)),)
$(error device.mk must include its PLATFORM_CONFIG)
endif
include build/xnu.mk
DEBUG_SUFFIX :=
ifeq ($(LK_DEBUG),1)
BUILD_MODE := debug
DEBUG_SUFFIX := -debug
# Keep diagnostics/symbols without slowing all boot-time parsing and rendering.
DEBUG_FLAGS := -DLK_DEBUG -O2 -g3 -fno-omit-frame-pointer
else ifeq ($(LK_DEBUG),0)
BUILD_MODE := release
DEBUG_FLAGS := -O2 -g
else
$(error LK_DEBUG must be 0 or 1)
endif
ifneq ($(DIAGNOSTIC),none)
ifeq ($(filter $(DIAGNOSTIC),$(DEVICE_DIAGNOSTICS)),)
$(error Device $(DEVICE) does not support DIAGNOSTIC=$(DIAGNOSTIC))
endif
DIAGNOSTIC_SUFFIX := -$(DIAGNOSTIC)
ifneq ($(filter $(DIAGNOSTIC),ramoops ramoops-watchdog ramoops-display),)
DIAGNOSTIC_FLAGS += -DLK_DIAGNOSTIC_RAMOOPS
endif
ifneq ($(filter $(DIAGNOSTIC),ramoops-watchdog ramoops-display),)
DIAGNOSTIC_FLAGS += -DLK_DIAGNOSTIC_WATCHDOG
endif
ifeq ($(DIAGNOSTIC),ramoops-display)
DIAGNOSTIC_FLAGS += -DLK_DIAGNOSTIC_DISPLAY
endif
endif
LK_MEMU_MIUIX ?= 0
ifeq ($(LK_MEMU_MIUIX),1)
DIAGNOSTIC_FLAGS += -DLK_MEMU_MIUIX
else ifneq ($(LK_MEMU_MIUIX),0)
$(error LK_MEMU_MIUIX must be 0 or 1)
endif

LK_XNU_BOOTSTRAP ?= 0
ifeq ($(LK_XNU_BOOTSTRAP),1)
ifeq ($(strip $(XNU_BOOTSTRAP_DIAGNOSTIC)),)
$(error Device $(DEVICE) has no native XNU bootstrap profile)
endif
ifneq ($(DIAGNOSTIC),$(XNU_BOOTSTRAP_DIAGNOSTIC))
$(error XNU bootstrap requires DIAGNOSTIC=$(XNU_BOOTSTRAP_DIAGNOSTIC))
endif
DIAGNOSTIC_FLAGS += -DLK_XNU_BOOTSTRAP
DIAGNOSTIC_SUFFIX := $(DIAGNOSTIC_SUFFIX)-xnu-bootstrap
else ifneq ($(LK_XNU_BOOTSTRAP),0)
$(error LK_XNU_BOOTSTRAP must be 0 or 1)
endif
LK_IRQ_TEST ?= 0
ifeq ($(LK_IRQ_TEST),1)
ifeq ($(PLATFORM_VIRTUAL_TIMER_IRQ),)
$(error This platform has no verified virtual timer INTID)
endif
APPLICATION_MODULES += gic
DIAGNOSTIC_FLAGS += -DLK_DIAGNOSTIC_IRQ -DLK_VIRTUAL_TIMER_IRQ=$(PLATFORM_VIRTUAL_TIMER_IRQ)
DIAGNOSTIC_SUFFIX := $(DIAGNOSTIC_SUFFIX)-irq-test
else ifneq ($(LK_IRQ_TEST),0)
$(error LK_IRQ_TEST must be 0 or 1)
endif
LK_RNG_TEST ?= 0
ifeq ($(LK_RNG_TEST),1)
DIAGNOSTIC_FLAGS += -DLK_DIAGNOSTIC_RNG
DIAGNOSTIC_SUFFIX := $(DIAGNOSTIC_SUFFIX)-rng-test
MODULE_SOURCES_RNG := application/entropy/secure_probe.c
else ifneq ($(LK_RNG_TEST),0)
$(error LK_RNG_TEST must be 0 or 1)
endif
LK_XNU_SMP_TEST ?= 0
ifeq ($(LK_XNU_SMP_TEST),1)
ifneq ($(DEVICE_EMULATOR),1)
$(error LK_XNU_SMP_TEST is a QEMU-only fixture)
endif
DIAGNOSTIC_FLAGS += -DLK_XNU_SMP_TEST
DIAGNOSTIC_SUFFIX := $(DIAGNOSTIC_SUFFIX)-smp-test
else ifneq ($(LK_XNU_SMP_TEST),0)
$(error LK_XNU_SMP_TEST must be 0 or 1)
endif
LK_XNU_GUI_TEST ?= 0
ifeq ($(LK_XNU_GUI_TEST),1)
ifneq ($(DEVICE_EMULATOR):$(LK_XNU_SMP_TEST),1:1)
$(error LK_XNU_GUI_TEST requires the QEMU SMP fixture)
endif
DIAGNOSTIC_FLAGS += -DLK_XNU_GUI_TEST
DIAGNOSTIC_SUFFIX := $(DIAGNOSTIC_SUFFIX)-gui-test
else ifneq ($(LK_XNU_GUI_TEST),0)
$(error LK_XNU_GUI_TEST must be 0 or 1)
endif
LK_XNU_WIFI_OWNER_TEST ?= 0
ifeq ($(LK_XNU_WIFI_OWNER_TEST),1)
ifneq ($(DEVICE_EMULATOR):$(LK_XNU_SMP_TEST),1:1)
$(error LK_XNU_WIFI_OWNER_TEST requires the QEMU SMP fixture)
endif
DIAGNOSTIC_FLAGS += -DLK_XNU_WIFI_OWNER_TEST
else ifneq ($(LK_XNU_WIFI_OWNER_TEST),0)
$(error LK_XNU_WIFI_OWNER_TEST must be 0 or 1)
endif
MODULE_SOURCES :=
MODULE_CONFIGS := $(addsuffix /module.mk,$(addprefix application/,$(APPLICATION_MODULES)))
include $(MODULE_CONFIGS)
MODULE_SOURCES += $(MODULE_SOURCES_RNG)
APP_INCLUDE_FLAGS := -Iapplication/include
PLATFORM_INCLUDE_FLAGS := $(addprefix -I,$(PLATFORM_INCLUDES))

TOOLCHAIN ?= gnu
ifeq ($(TOOLCHAIN),gnu)
TOOLS := $(shell python3 build/toolchain.py --prefix)
COMPILER := $(TOOLS)/bin/aarch64-none-elf-gcc
LINKER := $(TOOLS)/bin/aarch64-none-elf-ld
OBJCOPY := $(TOOLS)/bin/aarch64-none-elf-objcopy
else ifeq ($(TOOLCHAIN),llvm)
LLVM ?= $(CURDIR)/build/tools/llvm/usr/lib/llvm-18/bin
COMPILER := $(LLVM)/clang
LINKER := $(LLVM)/ld.lld
OBJCOPY := $(LLVM)/llvm-objcopy
TARGET_FLAGS := --target=aarch64-none-elf
else
$(error Unsupported TOOLCHAIN: $(TOOLCHAIN))
endif
ifneq ($(strip $(XNU_UFS_ROOT_PARTITION)),)
TARGET_FLAGS += -DLK_XNU_ROOT_PARTITION='"$(XNU_UFS_ROOT_PARTITION)"'
endif
ifneq ($(strip $(DISPLAY_DPI)),)
TARGET_FLAGS += -DLK_DISPLAY_DPI=$(DISPLAY_DPI)
endif
XNU_BUNDLE ?=
WIFI_FIRMWARE_BUNDLE ?=
BUNDLE_SUFFIX := $(if $(strip $(XNU_BUNDLE)),-xnu-bundle)
WIFI_SUFFIX := $(if $(strip $(WIFI_FIRMWARE_BUNDLE)),-wifi-bundle)
OUT := out/$(DEVICE)/$(TOOLCHAIN)$(DIAGNOSTIC_SUFFIX)$(BUNDLE_SUFFIX)$(WIFI_SUFFIX)$(DEBUG_SUFFIX)
QEMU_OUT := out/qemu-virt/$(TOOLCHAIN)$(DEBUG_SUFFIX)
SOURCES := application/arch/arm64/entry.S application/arch/arm64/exception.c application/main.c $(MODULE_SOURCES) \
           $(PLATFORM_SOURCES) $(DEVICE_SOURCES)
OBJECTS := $(addprefix $(OUT)/,$(addsuffix .o,$(SOURCES)))
ifneq ($(strip $(XNU_BUNDLE)),)
OBJECTS += $(OUT)/xnu-payload.o
.PHONY: force-xnu-bundle
# Recreate this data-only object even when switching to an older payload path.
# No generated assembly or binary enters the source tree.
$(OUT)/xnu-payload.o: $(XNU_BUNDLE) force-xnu-bundle | toolchain
	@mkdir -p $(@D)
	$(OBJCOPY) -I binary -O elf64-littleaarch64 -B aarch64 \
		--rename-section .data=.xnu_payload,alloc,load,readonly,data,contents "$<" "$@"
endif
ifneq ($(strip $(WIFI_FIRMWARE_BUNDLE)),)
OBJECTS += $(OUT)/wifi-payload.o
.PHONY: force-wifi-bundle
$(OUT)/wifi-payload.o: $(WIFI_FIRMWARE_BUNDLE) force-wifi-bundle | toolchain
	@mkdir -p $(@D)
	$(OBJCOPY) -I binary -O elf64-littleaarch64 -B aarch64 \
		--rename-section .data=.wifi_payload,alloc,load,readonly,data,contents "$<" "$@"
endif
DEPFILES := $(OBJECTS:.o=.d) $(OUT)/build/tests/exception_entry.c.d $(OUT)/build/tests/smp_entry.c.d $(OUT)/build/tests/main_handoff.c.d
DEPFILES += $(OUT)/build/tests/menu_entry.c.d
DEPFILES += $(OUT)/build/tests/xnu_entry.c.d $(OUT)/build/tests/xnu_payload.S.d
DEPFILES += $(OUT)/build/tests/xnu_kernel_entry.c.d $(OUT)/build/tests/xnu_vc_entry.c.d
DEPFILES += $(OUT)/build/tests/irq_entry.c.d $(OUT)/build/tests/secure_rng_entry.c.d
CFLAGS := $(TARGET_FLAGS) $(DIAGNOSTIC_FLAGS) $(PLATFORM_FLAGS) $(DEBUG_FLAGS) \
          -DLK_BUILD_PROFILE='"$(TOOLCHAIN)/$(DIAGNOSTIC)/$(BUILD_MODE)"' -march=armv8-a -ffreestanding -fno-builtin \
          -DLK_SOC_VENDOR='"$(SOC_VENDOR)"' -DLK_SOC_NAME='"$(SOC)"' \
          -fno-stack-protector -fpie -fvisibility=hidden -ffunction-sections -fdata-sections -mgeneral-regs-only -mstrict-align \
          -Wall -Wextra -Werror $(APP_INCLUDE_FLAGS) $(PLATFORM_INCLUDE_FLAGS) -MMD -MP

# CLI flags are build inputs, including when a user reuses --out. Preserve the
# stamp's mtime on identical settings so normal incremental builds stay fast.
export LK_CFG_CFLAGS := $(CFLAGS)
export LK_CFG_COMPILER := $(COMPILER)
export LK_CFG_SOURCES := $(SOURCES)
export LK_CFG_DEVICE_CONFIG := $(DEVICE_CONFIG)
.PHONY: force-lk-config
$(OUT)/build-config.json: force-lk-config build/stamp.py
	@python3 build/stamp.py "$@"

.PHONY: all toolchain xnu-source xnu-linux xnu-linux-tools xnu-linux-headers xnu-linux-smoke xnu-bundle-smoke irq-smoke rng-smoke check smoke test boot boot-v2 boot-v2-dt-table clean
all: $(OUT)/lk.bin

.PHONY: ios-tools
ios-tools:
	python3 build/bootstrap-ios-tools.py --jobs "$(XNU_JOBS)"

xnu-source:
	python3 build/fetch-xnu.py

# Linux native host tools and an experimental source-only ARM64 XNU kernel.
# The original Apple checkout remains untouched; hardware testing is separate.
xnu-linux:
	python3 build/xnu-linux.py kernel --device-config "$(DEVICE_CONFIG)" --jobs "$(XNU_JOBS)" --out "$(XNU_BUILD_OUT)"

# Prepare a separately selected physical disk-root payload. Does not flash,
# format, resize or select a root device for normal/probe builds.
XNU_BUILD_OUT ?= out/$(DEVICE)/xnu/linux
XNU_JOBS ?= 8
XNU_KERNEL ?= $(XNU_BUILD_OUT)/kernel
XNU_STORAGE_STATS ?= 0
XNU_TOUCH_DEBUG ?= 0
XNU_POWER_DEBUG ?= 0
XNU_WIFI_PROBE ?= 0
XNU_DESKTOP ?= 0
XNU_UI_DIAGNOSTICS ?= 0
ifeq ($(XNU_POWER_DEBUG),1)
XNU_POWER_FLAGS := yukino-power-debug=1
else ifneq ($(XNU_POWER_DEBUG),0)
$(error XNU_POWER_DEBUG must be 0 or 1)
endif
ifeq ($(XNU_WIFI_PROBE),1)
XNU_WIFI_FLAGS := yukino-wifi-probe=1
else ifneq ($(XNU_WIFI_PROBE),0)
$(error XNU_WIFI_PROBE must be 0 or 1)
endif
ifeq ($(XNU_TOUCH_DEBUG),1)
XNU_TOUCH_FLAGS := yukino-touch-debug=1
else ifneq ($(XNU_TOUCH_DEBUG),0)
$(error XNU_TOUCH_DEBUG must be 0 or 1)
endif
ifeq ($(XNU_STORAGE_STATS),1)
XNU_STORAGE_FLAGS := yukino-storage-stats=1
else ifneq ($(XNU_STORAGE_STATS),0)
$(error XNU_STORAGE_STATS must be 0 or 1)
endif
ifeq ($(XNU_UI_DIAGNOSTICS),1)
XNU_UI_FLAGS := yukino-crash-log=1
else ifneq ($(XNU_UI_DIAGNOSTICS),0)
$(error XNU_UI_DIAGNOSTICS must be 0 or 1)
endif
XNU_UFS_PAYLOAD ?= out/$(DEVICE)/xnu-ufs-root.bin
ifeq ($(XNU_DESKTOP),1)
XNU_DESKTOP_FLAGS := yukino-desktop=1
else ifneq ($(XNU_DESKTOP),0)
$(error XNU_DESKTOP must be 0 or 1)
endif

.PHONY: xnu-ufs-payload
xnu-ufs-payload:
	@test -n "$(XNU_CPU_COUNT)" || { echo 'Set the device XNU_CPU_COUNT'; exit 1; }
	@test -n "$(XNU_UFS_ROOT_PARTITION)" || { echo 'Set a device-specific XNU_UFS_ROOT_PARTITION'; exit 1; }
	python3 build/pack-xnu.py --kernel "$(XNU_KERNEL)" \
		--command-line "$(XNU_BOOT_ARGS) cpus=$(XNU_CPU_COUNT) yukino-root-partition=$(XNU_UFS_ROOT_PARTITION) $(XNU_STORAGE_FLAGS) $(XNU_TOUCH_FLAGS) $(XNU_POWER_FLAGS) $(XNU_WIFI_FLAGS) $(XNU_DESKTOP_FLAGS) $(XNU_UI_FLAGS)" \
		--output "$(XNU_UFS_PAYLOAD)" --report "$(XNU_UFS_PAYLOAD).json"

xnu-linux-tools:
	python3 build/xnu-linux.py tools --device-config "$(DEVICE_CONFIG)" --jobs "$(XNU_JOBS)" --out "$(XNU_BUILD_OUT)"

xnu-linux-headers:
	python3 build/xnu-linux.py headers --device-config "$(DEVICE_CONFIG)" --jobs "$(XNU_JOBS)" --out "$(XNU_BUILD_OUT)"

xnu-linux-smoke: xnu-linux
	$(MAKE) DEVICE=qemu-virt DEVICE_CONFIG=devices/qemu-virt/device.mk OUT=out/qemu-virt/llvm$(DEBUG_SUFFIX) LK_XNU_BOOTSTRAP=0 DIAGNOSTIC=none LK_RNG_TEST=0 XNU_BUNDLE= TOOLCHAIN=llvm out/qemu-virt/llvm$(DEBUG_SUFFIX)/xnu-kernel.bin
	python3 build/xnu-kernel-smoke.py out/qemu-virt/llvm$(DEBUG_SUFFIX)/xnu-kernel.bin --kernel "$(XNU_KERNEL)"

# Requires an already built source-only kernel; never refreshes shared tools
# while a compiler may be running in another validation job.
xnu-bundle-smoke:
	python3 build/pack-xnu.py --kernel "$(XNU_KERNEL)" \
		--command-line '-v serial=3 debug=0x8 keepsyms=1 -noprogress yukino-irq-test=1' \
		--output out/xnu/embedded-smoke/$(TOOLCHAIN)/payload.bin
	$(MAKE) DEVICE=qemu-virt DEVICE_CONFIG=devices/qemu-virt/device.mk OUT=out/qemu-virt/$(TOOLCHAIN)-xnu-bundle$(DEBUG_SUFFIX) LK_XNU_BOOTSTRAP=0 DIAGNOSTIC=none LK_RNG_TEST=0 XNU_BUNDLE=out/xnu/embedded-smoke/$(TOOLCHAIN)/payload.bin \
		out/qemu-virt/$(TOOLCHAIN)-xnu-bundle$(DEBUG_SUFFIX)/xnu-kernel.bin
	python3 build/xnu-kernel-smoke.py out/qemu-virt/$(TOOLCHAIN)-xnu-bundle$(DEBUG_SUFFIX)/xnu-kernel.bin \
		--embedded --kernel "$(XNU_KERNEL)" --output out/xnu/embedded-smoke/$(TOOLCHAIN)

irq-smoke:
	$(MAKE) DEVICE=qemu-virt DEVICE_CONFIG=devices/qemu-virt/device.mk OUT=out/qemu-virt/$(TOOLCHAIN)-irq-test$(DEBUG_SUFFIX) LK_XNU_BOOTSTRAP=0 DIAGNOSTIC=none LK_RNG_TEST=0 XNU_BUNDLE= LK_IRQ_TEST=1 out/qemu-virt/$(TOOLCHAIN)-irq-test$(DEBUG_SUFFIX)/irq-test.bin out/qemu-virt/$(TOOLCHAIN)-irq-test$(DEBUG_SUFFIX)/irq-secure.bin
	python3 build/irq-smoke.py out/qemu-virt/$(TOOLCHAIN)-irq-test$(DEBUG_SUFFIX)/irq-test.bin --firmware out/qemu-virt/$(TOOLCHAIN)-irq-test$(DEBUG_SUFFIX)/irq-secure.bin --output out/tests/irq/$(TOOLCHAIN)$(DEBUG_SUFFIX)

rng-smoke:
	$(MAKE) DEVICE=qemu-virt DEVICE_CONFIG=devices/qemu-virt/device.mk OUT=out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX) LK_XNU_BOOTSTRAP=0 DIAGNOSTIC=none XNU_BUNDLE= LK_IRQ_TEST=0 LK_RNG_TEST=1 \
		out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX)/secure-rng.bin \
		out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX)/secure-rng-firmware.bin \
		out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX)/secure-rng-el2-firmware.bin
	python3 build/secure-rng-smoke.py out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX)/secure-rng.bin \
		--firmware out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX)/secure-rng-firmware.bin \
		--el2-firmware out/qemu-virt/$(TOOLCHAIN)-rng-test$(DEBUG_SUFFIX)/secure-rng-el2-firmware.bin \
		--output out/tests/rng/$(TOOLCHAIN)$(DEBUG_SUFFIX)

toolchain:
ifeq ($(TOOLCHAIN),gnu)
	bash build/bootstrap-toolchain.sh
else
	@test -x "$(COMPILER)" -a -x "$(LINKER)" -a -x "$(OBJCOPY)"
endif

$(OUT)/%.c.o: %.c build/lk.mk $(DEVICE_CONFIG) $(PLATFORM_CONFIG) $(MODULE_CONFIGS) $(OUT)/build-config.json | toolchain
	@mkdir -p $(@D)
	$(COMPILER) $(CFLAGS) -std=c11 -c $< -o $@

$(OUT)/%.S.o: %.S build/lk.mk $(DEVICE_CONFIG) $(PLATFORM_CONFIG) $(MODULE_CONFIGS) $(OUT)/build-config.json | toolchain
	@mkdir -p $(@D)
	$(COMPILER) $(CFLAGS) -c $< -o $@

$(OUT)/lk.elf: $(OBJECTS) application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined \
		--fatal-warnings --gc-sections --emit-relocs -Map=$(OUT)/lk.map $(OBJECTS) -o $@

$(OUT)/lk.bin: $(OUT)/lk.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

# An isolated QEMU fixture exercises the same vectors and exception handler.
$(OUT)/exception.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/exception_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs \
		$(filter %.o,$^) -o $@

$(OUT)/exception.bin: $(OUT)/exception.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/smp.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/smp_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs --wrap=lk_secondary_entry \
		$(filter %.o,$^) -o $@

$(OUT)/smp.bin: $(OUT)/smp.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/main-handoff.elf: $(OBJECTS) $(OUT)/build/tests/main_handoff.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs \
		--wrap=lk_hardware_probe --wrap=lk_platform_smp_config --wrap=lk_smp_handoff $(filter %.o,$^) -o $@

$(OUT)/main-handoff.bin: $(OUT)/main-handoff.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/menu.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/menu_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs $(filter %.o,$^) -o $@

$(OUT)/menu.bin: $(OUT)/menu.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/xnu-flow.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/xnu_entry.c.o $(OUT)/build/tests/xnu_payload.S.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs \
		--wrap=lk_platform_xnu_profile --wrap=lk_psci_call $(filter %.o,$^) -o $@

$(OUT)/xnu-flow.bin: $(OUT)/xnu-flow.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/xnu-kernel.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/xnu_kernel_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs \
		--wrap=lk_platform_xnu_profile $(filter %.o,$^) -o $@

$(OUT)/xnu-kernel.bin: $(OUT)/xnu-kernel.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/xnu-vc-kernel.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/xnu_vc_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs \
		--wrap=lk_platform_xnu_profile $(filter %.o,$^) -o $@

$(OUT)/xnu-vc-kernel.bin: $(OUT)/xnu-vc-kernel.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/irq-test.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/irq_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs $(filter %.o,$^) -o $@

$(OUT)/irq-test.bin: $(OUT)/irq-test.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

# Separate test-only EL3 image; production lk continues to reject EL3 entry.
$(OUT)/irq-secure.elf: $(OUT)/build/tests/irq_secure.S.o | toolchain
	$(LINKER) -Ttext=0 --entry=irq_secure_reset --no-undefined --fatal-warnings $< -o $@

$(OUT)/irq-secure.bin: $(OUT)/irq-secure.elf | toolchain
	$(OBJCOPY) -O binary $< $@

$(OUT)/secure-rng.elf: $(filter-out $(OUT)/application/main.c.o,$(OBJECTS)) $(OUT)/build/tests/secure_rng_entry.c.o application/arch/arm64/link.ld | toolchain
	$(LINKER) -T application/arch/arm64/link.ld --no-undefined --fatal-warnings --gc-sections --emit-relocs $(filter %.o,$^) -o $@

$(OUT)/secure-rng.bin: $(OUT)/secure-rng.elf build/check-image.py | toolchain
	$(OBJCOPY) -O binary $< $@
	python3 build/check-image.py $@ --elf $<

$(OUT)/secure-rng-firmware.elf: $(OUT)/build/tests/secure_rng_firmware.S.o | toolchain
	$(LINKER) -Ttext=0 --entry=rng_fixture_reset --no-undefined --fatal-warnings $< -o $@

$(OUT)/secure-rng-firmware.bin: $(OUT)/secure-rng-firmware.elf | toolchain
	$(OBJCOPY) -O binary $< $@

$(OUT)/secure-rng-el2-firmware.o: build/tests/secure_rng_firmware.S build/lk.mk | toolchain
	@mkdir -p $(@D)
	$(COMPILER) $(CFLAGS) -DLK_TEST_RNG_EL2 -c $< -o $@

$(OUT)/secure-rng-el2-firmware.elf: $(OUT)/secure-rng-el2-firmware.o | toolchain
	$(LINKER) -Ttext=0 --entry=rng_fixture_reset --no-undefined --fatal-warnings $< -o $@

$(OUT)/secure-rng-el2-firmware.bin: $(OUT)/secure-rng-el2-firmware.elf | toolchain
	$(OBJCOPY) -O binary $< $@

check: all
	python3 build/check-image.py $(OUT)/lk.bin --elf $(OUT)/lk.elf

include build/tests.mk

boot: all
	@test -n "$(BOOT_HEADER)" || { echo 'Set BOOT_HEADER to the captured stock boot header'; exit 1; }
	python3 build/pack-boot.py --header "$(BOOT_HEADER)" --kernel $(OUT)/lk.bin --output $(OUT)/boot.img $(if $(BOOT_KERNEL_COMPRESSION),--compression "$(BOOT_KERNEL_COMPRESSION)")

boot-v2: all
	@test -n "$(BOOT_HEADER)" -a -n "$(VENDOR_BOOT)" || { echo 'Set BOOT_HEADER and VENDOR_BOOT to captured originals'; exit 1; }
	python3 build/pack-boot-v2.py --header "$(BOOT_HEADER)" --vendor-boot "$(VENDOR_BOOT)" \
		--kernel $(OUT)/lk.bin $(if $(LIVE_FDT),--live-fdt "$(LIVE_FDT)") \
		$(if $(XNU_PAYLOAD),--ramdisk "$(XNU_PAYLOAD)") \
		$(if $(BOOT_PARTITION_SIZE),--partition-size "$(BOOT_PARTITION_SIZE)") \
		$(if $(BOOT_KERNEL_COMPRESSION),--compression "$(BOOT_KERNEL_COMPRESSION)") \
		--output $(OUT)/lk-boot-v2.img --report $(OUT)/lk-boot-v2.json

# Android boot v2 image that embeds the captured DT table directly, for devices
# whose boot header already records dtb_size/dtb_addr and whose vendor_boot is
# unusable (chopin: all-zero vendor_boot).  Inputs are captured originals:
#   BOOT_HEADER  captured v2 header (>=1660 bytes)
#   DT_TABLE     the DT table bytes found inside that captured boot image
# The packer is offline-validated and never signs; see build/pack-boot-chopin.py.
.PHONY: boot-v2-dt-table
boot-v2-dt-table: all
	@test -n "$(BOOT_HEADER)" -a -n "$(DT_TABLE)" || { echo 'Set BOOT_HEADER and DT_TABLE to captured originals'; exit 1; }
	python3 build/pack-boot-chopin.py --header "$(BOOT_HEADER)" --dtb "$(DT_TABLE)" --kernel $(OUT)/lk.bin \
		$(if $(BOOT_PARTITION_SIZE),--partition-size "$(BOOT_PARTITION_SIZE)") \
		$(if $(BOOT_KERNEL_COMPRESSION),--compression "$(BOOT_KERNEL_COMPRESSION)") \
		--output $(OUT)/lk-boot-v2-dt-table.img --report $(OUT)/lk-boot-v2-dt-table.json

smoke: out/tests/simplefb_test out/tests/xnu_test
	$(MAKE) DEVICE=qemu-virt DEVICE_CONFIG=devices/qemu-virt/device.mk OUT=$(QEMU_OUT) LK_XNU_BOOTSTRAP=0 DIAGNOSTIC=none LK_RNG_TEST=0 XNU_BUNDLE= all $(QEMU_OUT)/exception.bin $(QEMU_OUT)/smp.bin $(QEMU_OUT)/main-handoff.bin $(QEMU_OUT)/menu.bin $(QEMU_OUT)/xnu-flow.bin
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) $(QEMU_OUT)/lk.bin
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --exception $(QEMU_OUT)/exception.bin
	./out/tests/simplefb_test --dtb out/tests/simplefb.dtb
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --framebuffer --dtb out/tests/simplefb.dtb $(QEMU_OUT)/lk.bin
	./out/tests/simplefb_test --overlap-dtb out/tests/simplefb-overlap.dtb
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --reject-framebuffer --dtb out/tests/simplefb-overlap.dtb $(QEMU_OUT)/lk.bin
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --smp --cpus 8 $(QEMU_OUT)/smp.bin
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --smp --cpus 4 $(QEMU_OUT)/smp.bin
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --handoff --cpus 8 --framebuffer --dtb out/tests/simplefb.dtb $(QEMU_OUT)/main-handoff.bin
	python3 build/menu-smoke.py $(QEMU_OUT)/menu.bin
	./out/tests/xnu_test --payload out/tests/xnu-fixture.macho
	python3 build/smoke.py $(if $(filter 1,$(LK_DEBUG)),--debug) --xnu-payload out/tests/xnu-fixture.macho $(QEMU_OUT)/lk.bin
	python3 build/xnu-smoke.py $(QEMU_OUT)/xnu-flow.bin

clean:
	rm -rf -- $(OUT)

.PHONY: android-capture
android-capture:
	python3 build/android-capture.py --test

-include $(DEPFILES)
