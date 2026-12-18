# A lightweight configuration query: no compiler, downloads or build outputs.
ifeq ($(strip $(DEVICE_CONFIG)),)
$(error Set DEVICE_CONFIG to a device.mk)
endif
include $(DEVICE_CONFIG)
include build/xnu.mk
CONFIG_KEYS := DEVICE_CONFIG SOC_VENDOR SOC PLATFORM_CONFIG PLATFORM_INCLUDES \
    DEVICE_DIAGNOSTICS XNU_BOOTSTRAP_DIAGNOSTIC XNU_NATIVE_SUPPORTED \
    XNU_COMMON_SOURCES XNU_PLATFORM_SOURCES XNU_DEVICE_SOURCES XNU_SOURCE_MAP
.PHONY: config
config:
	@python3 build/config.py --emit $(foreach key,$(CONFIG_KEYS),"$(key)=$(strip $($(key)))")
