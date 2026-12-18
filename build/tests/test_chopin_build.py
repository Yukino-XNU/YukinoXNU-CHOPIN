"""Regression for the xiaomi-chopin build contract.

Pins the product contract so a later edit cannot silently change the platform
name, re-enable an unverified hardware path or flip XNU handoff on.  Evidence
tags follow the porting guide: source-confirmed / offline model / QEMU / user
device / unknown.  The diagnostic variants below are offline+QEMU verified only.

Run from the repository root: python3 build/tests/test_chopin_build.py
"""
import json
import subprocess
import unittest


def make_config(device_config):
    output = subprocess.check_output(
        ["make", "--no-print-directory", "-s", "-f", "build/config.mk",
         "DEVICE_CONFIG=" + device_config], text=True)
    return json.loads(output)


class ChopinBuildTest(unittest.TestCase):
    def test_product_is_discovered(self):
        listing = subprocess.check_output(["python3", "build/config.py", "--list"], text=True)
        self.assertIn("xiaomi-chopin", listing)
        resolved = subprocess.check_output(
            ["python3", "build/config.py", "--resolve", "chopin"], text=True).strip()
        self.assertEqual(resolved, "devices/mediatek/xiaomi-chopin/device.mk")
        resolved_alias = subprocess.check_output(
            ["python3", "build/config.py", "--resolve", "xiaomi-chopin"], text=True).strip()
        self.assertEqual(resolved_alias, resolved)

    def test_config_contract(self):
        config = make_config("devices/mediatek/xiaomi-chopin/device.mk")
        self.assertEqual(config["SOC_VENDOR"], "mediatek")
        self.assertEqual(config["SOC"], "MT6893")
        self.assertEqual(config["PLATFORM_CONFIG"], "platform/mediatek/MT6893/platform.mk")
        self.assertEqual(config["PLATFORM_INCLUDES"], "platform/mediatek/MT6893/include")
        # Diagnostic variants are exactly the offline-verified ones: entry
        # recorder, ramoops console, and the display-handoff probe (which is not
        # wired into the delivered device candidate until MMIO is approved).
        self.assertEqual(config["DEVICE_DIAGNOSTICS"].split(),
                         ["chopin-boot", "ramoops", "ramoops-display"])
        self.assertEqual(config["XNU_NATIVE_SUPPORTED"].strip(), "")
        self.assertEqual(config["XNU_BOOTSTRAP_DIAGNOSTIC"].strip(), "")

    def test_platform_and_device_sources_exist(self):
        from pathlib import Path
        required = [
            "platform/mediatek/MT6893/platform.mk",
            "platform/mediatek/MT6893/early.c",
            "platform/mediatek/MT6893/bootinfo.c",
            "platform/mediatek/MT6893/display.c",
            "platform/mediatek/MT6893/include/platform/bootinfo.h",
            "platform/mediatek/MT6893/include/platform/display.h",
            "platform/mediatek/MT6893/include/platform/mt6893.h",
            "platform/mediatek/MT6893/include/platform/mt6893_diag.h",
            "platform/mediatek/MT6893/entry_diag.S",
            "platform/mediatek/MT6893/diag_record.c",
            "platform/mediatek/MT6893/diag_report.c",
            "platform/mediatek/MT6893/diag_uart_logic.c",
            "platform/mediatek/MT6893/uart_hw.c",
            "devices/mediatek/xiaomi-chopin/device.mk",
            "devices/mediatek/xiaomi-chopin/memory_map.c",
            "devices/mediatek/xiaomi-chopin/framebuffer.c",
            "devices/mediatek/xiaomi-chopin/input.c",
            "devices/mediatek/xiaomi-chopin/pstore.c",
            "build/pack-boot-chopin.py",
            "build/tests/chopin_memory_map_test.c",
            "build/tests/chopin_drivers_test.c",
            "build/tests/chopin_boot_diag_test.c",
            "build/tests/chopin_pstore_test.c",
            "build/tests/chopin_display_test.c",
            "build/tests/chopin_log_order_test.c",
            "build/tests/qemu-chopin-m9e.dts",
            "build/tests/chopin-pstore.dts",
            "build/tests/fixtures/chopin-pstore.dtb",
            "build/tests/fixtures/qemu-chopin-m9e.dtb",
            "build/tests/fixtures/chopin-memory.dtb",
        ]
        for path in required:
            self.assertTrue(Path(path).is_file(), path)
        device_mk = Path("devices/mediatek/xiaomi-chopin/device.mk").read_text()
        self.assertIn("BOOT_PARTITION_SIZE := 134217728", device_mk)

    def test_platform_keeps_unverified_paths_disabled(self):
        from pathlib import Path
        early = Path("platform/mediatek/MT6893/early.c").read_text()
        self.assertIn("int lk_platform_smp_config", early)
        self.assertIn("return -1;", early)
        self.assertNotIn("lk_psci_call", early)
        self.assertIn(".unavailable = ", early)
        self.assertIn("LK_CHOPIN_ENTRY_DIAGNOSTIC", early)
        # The stock-LK watchdog state on chopin is unverified: the diagnostic is
        # a stub that performs no register access.
        self.assertIn("lk_platform_watchdog_diagnostic", early)
        self.assertNotIn("0x10007000", early)

        platform_mk = Path("platform/mediatek/MT6893/platform.mk").read_text()
        allowed = ("-DLK_CHOPIN_ENTRY_DIAGNOSTIC", "-DLK_CHOPIN_DIAGNOSTIC_INFO",
                   "-DLK_CHOPIN_DIAG_QEMU", "-DLK_CHOPIN_BUILD_TAG",
                   "-DLK_CHOPIN_FAULT_SELFTEST")
        for line in platform_mk.splitlines():
            code = line.split("#", 1)[0].strip()
            self.assertNotIn("LK_PLATFORM_SECURE_RNG", code, line)
            if "PLATFORM_FLAGS" in code:
                self.assertTrue(any(flag in code for flag in allowed), line)
        guard = "ifneq ($(filter $(DIAGNOSTIC),chopin-boot ramoops ramoops-display),)"
        self.assertIn(guard, platform_mk)
        guarded = platform_mk.split(guard, 1)[1]
        self.assertIn("entry_diag.S", guarded)
        self.assertIn("-DLK_CHOPIN_DIAGNOSTIC_INFO", guarded)
        # The scanout decoder is only linked for the display diagnostic.
        self.assertIn("ifeq ($(DIAGNOSTIC),ramoops-display)", platform_mk)
        self.assertIn("MT6893/display.c", platform_mk)
        self.assertIn("PLATFORM_VIRTUAL_TIMER_IRQ := 27", platform_mk)
        header = Path("platform/mediatek/MT6893/include/platform/mt6893.h").read_text()
        self.assertIn('"mediatek,MT6893"', header)

    def test_display_and_pstore_evidence_rules(self):
        from pathlib import Path
        framebuffer = Path("devices/mediatek/xiaomi-chopin/framebuffer.c").read_text()
        self.assertIn("lk_simplefb_from_fdt", framebuffer)
        self.assertIn("mt6893_boot_framebuffer", framebuffer)
        self.assertIn("display stays disabled", framebuffer)
        self.assertIn("lk_device_framebuffer_handoff", framebuffer)
        self.assertIn("LK_DIAGNOSTIC_DISPLAY", framebuffer)
        # The decoder must use MT6885/MT6893 register definitions, never MT6985.
        decoder = Path("platform/mediatek/MT6893/display.c").read_text()
        registers = Path("platform/mediatek/MT6893/include/platform/display.h").read_text()
        for marker in ("MT6893_OVL_LAYER_ADDR(n)", "MT6893_RDMA_MEM_START_ADDR",
                       "MT6893_DSI_MODE_CTRL", "0x0f40", "0x0014", "0x002c"):
            self.assertIn(marker, registers)
        self.assertIn("mt6893_display_probe", decoder)
        # No MT6985 register macros are defined anywhere in the decoder.
        self.assertNotIn("MT6985_", registers)
        pstore = Path("devices/mediatek/xiaomi-chopin/pstore.c").read_text()
        # ftrace/record defaults are part of the derivation, not optional extras.
        self.assertIn("RAMOOPS_DEFAULT_MEM_SIZE", pstore)
        self.assertIn("ramoops.ftrace_size", pstore)
        self.assertIn("ramoops.record_size", pstore)
        self.assertIn("ramoops.console_size", pstore)
        self.assertIn("ramoops.pmsg_size", pstore)
        self.assertIn("LK_DIAGNOSTIC_RAMOOPS", pstore)

    def test_log_order_contract(self):
        from pathlib import Path
        log_c = Path("application/log/log.c").read_text()
        self.assertIn("int lk_log_persist_ready(void)", log_c)
        # Readiness must only become true after a successful bind/replay.
        attach = log_c.split("int lk_log_persist_attach", 1)[1]
        self.assertIn("persist_ready = 0;", attach)
        self.assertIn("persist_ready = 1;", attach)
        early = Path("platform/mediatek/MT6893/early.c").read_text()
        self.assertIn("lk_log_persist_ready()", early)
        # The entry report must survive the ring reset: emitted at first output.
        self.assertIn("entry_emitted", early)
        self.assertIn("mt6893_diag_format_entry", early)
        # x0-x3 must survive the pre-main hook.
        entry = Path("platform/mediatek/MT6893/entry_diag.S").read_text()
        # x0-x3 are the arm64 boot arguments; x19/x20 are AAPCS callee-saved.
        self.assertIn("stp x19, x20, [sp, #-48]!", entry)
        self.assertIn("stp x0, x1, [sp, #16]", entry)
        self.assertIn("stp x2, x3, [sp, #32]", entry)
        self.assertIn("ldp x19, x20, [sp], #48", entry)

    def test_boot_v2_dt_table_target_exists(self):
        from pathlib import Path
        text = Path("build/lk.mk").read_text()
        self.assertIn("boot-v2-dt-table", text)
        self.assertIn("BOOT_HEADER", text)
        self.assertIn("DT_TABLE", text)
        self.assertIn("pack-boot-chopin.py", text)


if __name__ == "__main__":
    unittest.main(verbosity=1)
