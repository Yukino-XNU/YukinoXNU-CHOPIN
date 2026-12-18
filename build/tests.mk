# Host regression fixtures, including concrete board and SoC fixtures.
HOST_CC ?= cc
out/tests/runtime_memory.o: application/runtime/memory.c application/include/lk/memory.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Dmemcpy=lk_test_memcpy -Dmemset=lk_test_memset -c $< -o $@

out/tests/runtime_memory_test: build/tests/runtime_memory_test.c out/tests/runtime_memory.o build/lk.mk
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(filter %.c %.o,$^) -o $@

out/tests/cpu_test: build/tests/cpu_test.c application/cpu/dsu.c application/cpu/counter.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/cpu_test.c application/cpu/dsu.c application/cpu/counter.c -o $@

out/tests/hardware_test: build/tests/hardware_test.c application/runtime/hardware.c application/memory/emi.c application/cpu/dsu.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/hardware_test.c application/runtime/hardware.c application/memory/emi.c application/cpu/dsu.c -o $@

out/tests/fdt_test: build/tests/fdt_test.c application/fdt/fdt.c application/fdt/resources.c application/include/lk/fdt.h application/include/lk/types.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/fdt_test.c application/fdt/fdt.c application/fdt/resources.c -o $@

out/tests/memory_test: build/tests/memory_test.c application/fdt/fdt.c application/fdt/resources.c application/memory/ranges.c devices/mediatek/xiaomi-corot/memory_map.c application/include/lk/fdt.h application/include/lk/memory_map.h application/include/lk/memory.h application/include/lk/types.h application/include/lk/device.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_DIAGNOSTIC_RAMOOPS -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/memory_test.c application/fdt/fdt.c application/fdt/resources.c application/memory/ranges.c devices/mediatek/xiaomi-corot/memory_map.c -o $@

# xiaomi-chopin M6/M7 skeleton: host regression for the device memory policy.
out/tests/chopin_memory_map_test: build/tests/chopin_memory_map_test.c application/fdt/fdt.c application/fdt/resources.c application/memory/ranges.c devices/mediatek/xiaomi-chopin/memory_map.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/chopin_memory_map_test.c application/fdt/fdt.c application/fdt/resources.c application/memory/ranges.c devices/mediatek/xiaomi-chopin/memory_map.c -o $@

test: out/tests/chopin_memory_map_test

# xiaomi-chopin M8a: host regression for the UART / TOPRGU / TRNG drivers.
out/tests/chopin_drivers_test: build/tests/chopin_drivers_test.c platform/mediatek/MT6893/diagnostics.c platform/mediatek/MT6893/include/platform/mt6893_io.h $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include build/tests/chopin_drivers_test.c platform/mediatek/MT6893/diagnostics.c -o $@

test: out/tests/chopin_drivers_test

# xiaomi-chopin M8b: entry-record formatter regression (pure C, no MMIO).
out/tests/chopin_boot_diag_test: build/tests/chopin_boot_diag_test.c platform/mediatek/MT6893/diag_record.c platform/mediatek/MT6893/include/platform/mt6893_diag.h $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include build/tests/chopin_boot_diag_test.c platform/mediatek/MT6893/diag_record.c platform/mediatek/MT6893/diag_uart_logic.c -o $@

test: out/tests/chopin_boot_diag_test

# xiaomi-chopin M9d: ramoops console policy and persistent_ram backend regression.
out/tests/chopin_pstore_test: build/tests/chopin_pstore_test.c devices/mediatek/xiaomi-chopin/pstore.c application/pstore/console.c application/fdt/fdt.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_DIAGNOSTIC_RAMOOPS -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/chopin_pstore_test.c devices/mediatek/xiaomi-chopin/pstore.c \
		application/pstore/console.c application/fdt/fdt.c -o $@

test: out/tests/chopin_pstore_test

# xiaomi-chopin M9e: display decoder and diagnostic log ordering regression.
out/tests/chopin_display_test: build/tests/chopin_display_test.c platform/mediatek/MT6893/display.c application/simplefb/layout.c platform/mediatek/MT6893/include/platform/display.h $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include build/tests/chopin_display_test.c \
		platform/mediatek/MT6893/display.c application/simplefb/layout.c -o $@

out/tests/chopin_log_order_test: build/tests/chopin_log_order_test.c application/log/log.c application/pstore/console.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/chopin_log_order_test.c application/log/log.c \
		application/pstore/console.c -o $@

test: out/tests/chopin_display_test out/tests/chopin_log_order_test


# xiaomi-chopin M9i: watchdog driver and dual-pipeline display resolver.

boot_pmsg_diag_test: out/tests/chopin_pmsg_diag_test
out/tests/chopin_pmsg_diag_test: build/tests/chopin_pmsg_diag_test.c \
		application/pstore/pmsg_diag.c application/include/lk/pmsg_diag.h \
		$(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/chopin_pmsg_diag_test.c \
		application/pstore/pmsg_diag.c -o $@

out/tests/keyauth_test: build/tests/keyauth_test.c \
		platform/mediatek/MT6893/keyauth.c application/memu/keys.c \
		platform/mediatek/MT6893/include/platform/keyauth.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include \
		build/tests/keyauth_test.c platform/mediatek/MT6893/keyauth.c \
		application/memu/keys.c -o $@

out/tests/chopin_wdt_renew_test: build/tests/chopin_wdt_renew_test.c \
		platform/mediatek/MT6893/wdt_renew.c \
		platform/mediatek/MT6893/include/platform/wdt_renew.h \
		$(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include \
		build/tests/chopin_wdt_renew_test.c platform/mediatek/MT6893/wdt_renew.c -o $@

out/tests/chopin_watchdog_test: build/tests/chopin_watchdog_test.c \
		platform/mediatek/MT6893/watchdog.c \
		platform/mediatek/MT6893/include/platform/watchdog.h \
		$(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include \
		build/tests/chopin_watchdog_test.c platform/mediatek/MT6893/watchdog.c -o $@

out/tests/chopin_display_dual_test: build/tests/chopin_display_dual_test.c \
		platform/mediatek/MT6893/display.c application/simplefb/layout.c \
		platform/mediatek/MT6893/include/platform/display.h \
		$(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6893/include \
		build/tests/chopin_display_dual_test.c platform/mediatek/MT6893/display.c \
		application/simplefb/layout.c -o $@

test: out/tests/chopin_watchdog_test out/tests/chopin_display_dual_test out/tests/chopin_wdt_renew_test

out/tests/bootinfo_test: build/tests/bootinfo_test.c platform/mediatek/MT6985/bootinfo.c platform/mediatek/MT6985/include/platform/bootinfo.h application/fdt/fdt.c application/fdt/resources.c application/include/lk/fdt.h application/include/lk/types.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include build/tests/bootinfo_test.c \
		application/fdt/fdt.c application/fdt/resources.c platform/mediatek/MT6985/bootinfo.c -o $@

out/tests/watchdog_test: build/tests/watchdog_test.c platform/mediatek/MT6985/watchdog.c platform/mediatek/MT6985/include/platform/watchdog.h application/fdt/fdt.c application/fdt/resources.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include build/tests/watchdog_test.c \
		application/fdt/fdt.c application/fdt/resources.c platform/mediatek/MT6985/watchdog.c -o $@

out/tests/log_test: build/tests/log_test.c application/log/log.c application/pstore/console.c application/include/lk/pstore.h application/include/lk/log.h application/include/lk/platform.h application/include/lk/types.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/log_test.c application/log/log.c application/pstore/console.c -o $@

out/tests/debug_log_test: build/tests/log_test.c application/log/log.c application/pstore/console.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_DEBUG -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) build/tests/log_test.c application/log/log.c application/pstore/console.c -o $@

DISPLAY_TEST_SOURCES := build/tests/display_test.c platform/mediatek/MT6985/display.c platform/mediatek/MT6985/display_resources.c application/fdt/fdt.c application/fdt/resources.c application/simplefb/console.c application/simplefb/layout.c application/font/builtin.c
out/tests/display_test: $(DISPLAY_TEST_SOURCES) platform/mediatek/MT6985/include/platform/display.h $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_DISPLAY_TEST -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(DISPLAY_TEST_SOURCES) -o $@

out/tests/debug_display_test: $(DISPLAY_TEST_SOURCES) application/log/log.c application/pstore/console.c platform/mediatek/MT6985/include/platform/display.h $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_DEBUG -DLK_DISPLAY_TEST -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(DISPLAY_TEST_SOURCES) \
		application/log/log.c application/pstore/console.c -o $@

SIMPLEFB_TEST_SOURCES := build/tests/simplefb_test.c application/simplefb/fdt.c application/simplefb/console.c application/simplefb/layout.c application/font/builtin.c \
                         application/fdt/fdt.c application/fdt/resources.c application/log/log.c application/pstore/console.c \
                         platform/mediatek/MT6985/bootinfo.c devices/mediatek/xiaomi-corot/framebuffer.c
out/tests/simplefb_test: $(SIMPLEFB_TEST_SOURCES) build/tests/fill_cases.h $(wildcard application/include/lk/*.h) platform/mediatek/MT6985/include/platform/bootinfo.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		$(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(SIMPLEFB_TEST_SOURCES) -o $@

XNU_TEST_SOURCES := build/tests/xnu_test.c application/xnu/macho.c application/xnu/prepare.c application/xnu/platform.c application/xnu/payload.c \
                    application/xnu/trace.c \
                    application/xnu/adt.c application/xnu/boot_args.c application/memu/state.c application/memory/ranges.c \
                    application/simplefb/console.c application/simplefb/layout.c application/font/builtin.c
out/tests/xnu_test: $(XNU_TEST_SOURCES) $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(XNU_TEST_SOURCES) -o $@

XNU_ABI_TEST_SOURCES := build/tests/xnu_abi_test.c application/xnu/adt.c application/xnu/boot_args.c application/xnu/payload.c application/xnu/macho.c application/memory/ranges.c \
                        application/simplefb/console.c application/simplefb/layout.c application/font/builtin.c
out/tests/xnu_abi_test: $(XNU_ABI_TEST_SOURCES) $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(XNU_ABI_TEST_SOURCES) -o $@

out/tests/entropy_test: build/tests/entropy_test.c application/entropy/seed.c application/include/lk/entropy.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/random_test: build/tests/random_test.c application/entropy/random.c application/include/lk/entropy.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/keys_test: build/tests/keys_test.c application/memu/keys.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS)  $(filter %.c,$^) -o $@

out/tests/buttons_test: build/tests/buttons_test.c application/include/lk/buttons.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $< -o $@

out/tests/pmif_test: build/tests/pmif_test.c application/spmi/pmif.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS)  $(filter %.c,$^) -o $@

out/tests/corot_keys_test: build/tests/corot_keys_test.c devices/mediatek/xiaomi-corot/input.c application/memu/keys.c application/spmi/pmif.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(filter %.c,$^) -o $@

out/tests/gic_test: build/tests/gic_test.c application/gic/redistributor.c application/gic/affinity.c application/include/lk/gic.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/secure_rng_test: build/tests/secure_rng_test.c application/entropy/secure_probe.c application/entropy/secure_provider.c application/entropy/seed.c platform/mediatek/MT6985/entropy.c application/fdt/fdt.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/xnu_platform_test: application/simplefb/layout.c build/tests/xnu_platform_test.c application/xnu/platform.c application/xnu/adt.c application/fdt/fdt.c application/fdt/resources.c platform/mediatek/MT6985/xnu.c $(wildcard application/include/lk/*.h) platform/mediatek/MT6985/include/platform/xnu.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(filter %.c,$^) -o $@

# Optional read-only check against a captured live FDT, supplied as argv[1].
out/tests/xnu_handoff_test: build/tests/xnu_platform_test.c devices/mediatek/xiaomi-corot/touch.c devices/mediatek/xiaomi-corot/power.c devices/mediatek/xiaomi-corot/wifi.c application/xnu/platform.c application/xnu/adt.c application/fdt/fdt.c application/fdt/resources.c platform/mediatek/MT6985/xnu.c platform/mediatek/MT6985/entropy.c platform/mediatek/MT6985/display_resources.c platform/mediatek/MT6985/ufs_resources.c application/simplefb/console.c application/simplefb/layout.c application/font/builtin.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_XNU_BOOTSTRAP -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(filter %.c,$^) -o $@

test: out/tests/buttons_test out/tests/keys_test out/tests/pmif_test out/tests/corot_keys_test out/tests/gic_test out/tests/random_test out/tests/xnu_platform_test out/tests/entropy_test out/tests/xnu_abi_test out/tests/xnu_test out/tests/runtime_memory_test out/tests/hardware_test out/tests/cpu_test out/tests/fdt_test out/tests/memory_test out/tests/bootinfo_test out/tests/watchdog_test out/tests/display_test out/tests/debug_display_test out/tests/log_test out/tests/debug_log_test out/tests/simplefb_test
XNU_CONSOLE_TEST_SOURCES := build/tests/xnu_console_test.c application/xnu/kernel_console.c platform/mediatek/MT6985/xnu_console.c $(filter-out build/tests/display_test.c,$(DISPLAY_TEST_SOURCES))
out/tests/xnu_console_test: $(XNU_CONSOLE_TEST_SOURCES) build/tests/display_test.c $(wildcard build/tests/xnu_headers/*/*.h) $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -DLK_DISPLAY_TEST -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
		-Ibuild/tests/xnu_headers $(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(XNU_CONSOLE_TEST_SOURCES) -o $@

out/tests/xnu_trace_test: build/tests/xnu_trace_test.c application/xnu/trace.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/block_test: build/tests/block_test.c application/block/io.c application/block/gpt.c application/virtio/block.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -lz -o $@

out/tests/ufs_test: build/tests/ufs_test.c application/ufs/host.c application/ufs/scsi.c application/ufs/uic.c platform/mediatek/MT6985/ufs.c platform/mediatek/MT6985/xnu_storage.c $(wildcard application/include/lk/*.h) platform/mediatek/MT6985/include/platform/ufs.h build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(filter %.c,$^) -o $@

out/tests/block_cache_test: build/tests/block_cache_test.c application/block/cache.c application/block/io.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/block_cache_test

out/tests/block_queue_test: build/tests/block_queue_test.c application/block/queue.c application/include/lk/block_queue.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/block_queue_test

out/tests/fb_blit_test: build/tests/fb_blit_test.c application/simplefb/blit.c $(wildcard application/include/lk/*.h) build/lk.mk
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/xnu_frame_refs_test: build/tests/xnu_frame_refs_test.cpp application/include/lk/xnu_frame_refs.h application/include/lk/xnu_surface_use.h
	@mkdir -p $(@D)
	$(CXX) -std=c++17 -Wall -Wextra -Werror -O2 -g -pthread -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $< -o $@

out/tests/xnu_swap_test: build/tests/xnu_swap_test.c application/include/lk/xnu_swap.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $< -o $@

out/tests/xnu_user_memory_test: build/tests/xnu_user_memory_test.cpp build/tests/xnu_memory_headers/IOKit/IOMemoryDescriptor.h application/include/lk/xnu_user_memory.h
	@mkdir -p $(@D)
	$(CXX) -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -Ibuild/tests/xnu_memory_headers -Iapplication/include $< -o $@

out/tests/power_test: build/tests/power_test.c application/power/bq28z610.c application/power/mt6375.c application/i2c/mediatek.c application/include/lk/power.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/wifi_dma_test: build/tests/wifi_dma_test.c application/wifi/wfdma.c application/wifi/station_wire.c application/wifi/ios.c application/wifi/runtime.c application/wifi/scan.c application/wifi/nvram.c application/wifi/command.c application/wifi/firmware.c application/wifi/bundle.c application/include/lk/wifi_dma.h application/include/lk/wifi_runtime.h application/include/lk/wifi_nvram.h application/include/lk/wifi_scan.h application/include/lk/wifi_station.h application/include/lk/wifi_ios.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/wifi_runtime_test: build/tests/wifi_runtime_test.c application/wifi/rom.c application/wifi/command.c application/wifi/firmware.c application/wifi/bundle.c application/include/lk/wifi_runtime.h application/include/lk/wifi.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/wifi_power_test: build/tests/wifi_power_test.c application/gpio/mediatek.c application/wifi/power.c application/include/lk/wifi.h application/include/lk/gpio.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/wifi_test: build/tests/wifi_test.c application/wifi/firmware.c application/wifi/mt6639.c application/wifi/bundle.c application/include/lk/wifi.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/pcie_test: build/tests/pcie_test.c application/pcie/mediatek_gen3.c platform/mediatek/MT6985/pcie.c application/include/lk/pcie.h platform/mediatek/MT6985/include/platform/pcie.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) -Iplatform/mediatek/MT6985/include $(filter %.c,$^) -o $@

test: out/tests/wifi_dma_test out/tests/wifi_runtime_test out/tests/wifi_power_test out/tests/pcie_test out/tests/wifi_test out/tests/power_test out/tests/xnu_swap_test out/tests/xnu_frame_refs_test out/tests/secure_rng_test out/tests/xnu_trace_test out/tests/xnu_console_test out/tests/block_test out/tests/ufs_test out/tests/fb_blit_test out/tests/xnu_user_memory_test
	./out/tests/wifi_dma_test
	./out/tests/wifi_unified_test
	./out/tests/wifi_ios_test
	./out/tests/wifi_scan_test
	./out/tests/wifi_station_test
	./out/tests/wifi_nvram_test
	python3 build/tests/test_ext4.py
	./out/tests/wifi_runtime_test
	./out/tests/wifi_power_test
	./out/tests/pcie_test
	./out/tests/wifi_test
	./out/tests/power_test
	./out/tests/xnu_keybag_state_test
	./out/tests/touch_test
	./out/tests/xnu_frame_refs_test
	./out/tests/xnu_swap_test
	./out/tests/xnu_user_memory_test
	./out/tests/block_cache_test
	./out/tests/block_queue_test
	./out/tests/fb_blit_test
	./out/tests/block_test
	./out/tests/ufs_test
	./out/tests/xnu_console_test
	./out/tests/xnu_trace_test
	./out/tests/secure_rng_test
	./out/tests/xnu_platform_test
	./out/tests/entropy_test
	./out/tests/random_test
	./out/tests/gic_test
	./out/tests/buttons_test
	./out/tests/keys_test
	./out/tests/pmif_test
	./out/tests/corot_keys_test
	./out/tests/xnu_abi_test
	./out/tests/xnu_test
	./out/tests/runtime_memory_test
	./out/tests/hardware_test
	./out/tests/cpu_test
	./out/tests/fdt_test
	./out/tests/memory_test
	./out/tests/chopin_memory_map_test
	./out/tests/chopin_drivers_test
	./out/tests/chopin_boot_diag_test
	./out/tests/chopin_pstore_test
	./out/tests/chopin_display_test
	./out/tests/chopin_watchdog_test
	./out/tests/chopin_display_dual_test
	./out/tests/chopin_log_order_test
	./out/tests/bootinfo_test
	./out/tests/watchdog_test
	./out/tests/display_test
	./out/tests/debug_display_test
	./out/tests/log_test
	./out/tests/debug_log_test
	./out/tests/simplefb_test
	python3 build/tests/test_boot.py
	python3 build/tests/test_boot_v2.py
	python3 build/tests/test_capture.py
	python3 build/tests/test_inspect_lk.py
	python3 build/tests/test_log.py
	python3 build/tests/test_image.py
	python3 build/tests/test_pstore_log.py
	python3 build/tests/test_xnu_payload.py
	python3 build/tests/test_xnu_linux.py
	python3 build/tests/test_build.py
	python3 build/tests/test_chopin_build.py
	python3 build/tests/test_pack_boot_chopin.py
	python3 build/tests/test_mininit.py
	python3 build/tests/test_ios_root.py

out/tests/touch_test: build/tests/touch_test.c application/touch/goodix.c application/spi/mediatek.c application/include/lk/goodix.h application/include/lk/spi.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/touch_test

out/tests/xnu_keybag_state_test: build/tests/xnu_keybag_state_test.c application/include/lk/xnu_keybag_state.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g $(APP_INCLUDE_FLAGS) $< -o $@

test: out/tests/xnu_keybag_state_test


out/tests/wifi_unified_test: build/tests/wifi_unified_test.c application/wifi/runtime.c application/include/lk/wifi_runtime.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/wifi_unified_test

out/tests/ext4_test: build/tests/ext4_test.c application/ext4/read.c application/include/lk/ext4.h application/include/lk/endian.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

out/tests/wifi_nvram_test: build/tests/wifi_nvram_test.c application/wifi/nvram.c application/include/lk/wifi_nvram.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -O2 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/ext4_test out/tests/wifi_nvram_test

out/tests/wifi_ios_test: build/tests/wifi_ios_test.c application/wifi/ios.c application/include/lk/wifi_ios.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/wifi_ios_test

out/tests/wifi_scan_test: build/tests/wifi_scan_test.c application/wifi/scan.c application/wifi/station_wire.c application/wifi/ios.c application/include/lk/wifi_scan.h application/include/lk/wifi_station.h application/include/lk/wifi_runtime.h application/include/lk/wifi_ios.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-misleading-indentation -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) $(filter %.c,$^) -o $@

test: out/tests/wifi_scan_test

WIFI_STATION_SOURCES := application/wifi/station.c application/wifi/station_wire.c application/wifi/station_crypto.c application/wifi/ios.c application/wifi/runtime.c
WIFI_CRYPTO_SOURCES := $(addprefix build/tools/bearssl-source/src/,hash/sha1.c codec/dec32be.c codec/enc32be.c symcipher/aes_ct.c symcipher/aes_ct_dec.c symcipher/aes_ct_cbcdec.c)
out/tests/wifi_station_test: build/tests/wifi_station_test.c $(WIFI_STATION_SOURCES) $(WIFI_CRYPTO_SOURCES) application/include/lk/wifi_station.h application/include/lk/wifi_ios.h application/include/lk/wifi_runtime.h
	@mkdir -p $(@D)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -Wno-misleading-indentation -DBR_LE_UNALIGNED=0 -DBR_BE_UNALIGNED=0 -g -fsanitize=address,undefined $(APP_INCLUDE_FLAGS) \
		-Ibuild/tools/bearssl-source/inc -Ibuild/tools/bearssl-source/src $(filter %.c,$^) -o $@

test: out/tests/wifi_station_test
