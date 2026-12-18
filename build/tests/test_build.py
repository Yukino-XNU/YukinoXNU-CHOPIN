#!/usr/bin/env python3
"""Product inheritance, CLI forwarding/isolation and automatic dependencies."""
import importlib.util
import json
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "build"))
import config
import dependencies


class ProductBuild(unittest.TestCase):
    def cli(self, *args, ok=True, cwd=ROOT):
        r = subprocess.run([str(ROOT / "build.sh"), *args], cwd=cwd, text=True, capture_output=True)
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        return r.stdout

    def test_root_link_and_direct_entry(self):
        self.assertTrue((ROOT / "build.sh").is_symlink())
        self.assertEqual((ROOT / "build.sh").resolve(), ROOT / "build/build.sh")
        text = self.cli("--list", cwd=ROOT / "out")
        self.assertIn("xiaomi-corot", text)
        self.assertIn("qemu-virt", text)
        self.assertEqual(subprocess.check_output([str(ROOT / "build/build.sh"), "--list"], text=True), text)

    def test_cli_arguments_and_alias(self):
        out = self.cli("corot", "debug", "-j", "3", "--target", "boot-v2", "--diagnostic", "ramoops-display",
                       "--xnu-bootstrap", "--boot-header", "out/a header", "--set", "XNU_BOOT_ARGS=a b", "--dry-run")
        args = shlex.split(out.splitlines()[-1])
        self.assertIn("DEVICE=xiaomi-corot", args)
        self.assertIn("LK_DEBUG=1", args)
        self.assertIn("-j3", args)
        self.assertIn("BOOT_HEADER=" + str(ROOT / "out/a header"), args)
        self.assertIn("XNU_BOOT_ARGS=a b", args)
        self.assertEqual(args[-1], "boot-v2")
        for argv in (("../corot",), ("missing-phone",), ("corot", "wrong"),
                     ("corot", "-j", "0"), ("corot", "--set", "DEVICE=qemu-virt")):
            self.cli(*argv, "--dry-run", ok=False)

    def test_existing_make_configurations(self):
        phone = config.configuration(ROOT / "devices/mediatek/xiaomi-corot/device.mk")
        qemu = config.configuration(ROOT / "devices/qemu-virt/device.mk")
        self.assertEqual(phone["SOC"], "MT6985")
        self.assertEqual(qemu["SOC"], "virt")
        self.assertIn("platform/mediatek/MT6985/ufs.c", phone["XNU_PLATFORM_SOURCES"])
        self.assertNotIn("MT6985", phone["XNU_COMMON_SOURCES"])
        self.assertNotIn("mt6639.c", phone["XNU_COMMON_SOURCES"])
        self.assertEqual(qemu["XNU_PLATFORM_SOURCES"], "")
        self.assertEqual(qemu["XNU_DEVICE_SOURCES"], "")
        self.assertEqual(phone["XNU_NATIVE_SUPPORTED"], "1")

    def test_new_product_and_soc_without_engine_edits(self):
        base = ROOT / "out/tests/build-config"
        base.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix=".build-test-", dir=ROOT / "devices") as temporary:
            directory = Path(temporary) / "test-new-product"
            directory.mkdir()
            soc = base / "platform.mk"
            soc.write_text("PLATFORM_INCLUDES := out/tests/build-config/include\n"
                           "XNU_PLATFORM_SOURCES := application/ufs/uic.c\n")
            device = directory / "device.mk"
            device.write_text("SOC_VENDOR := testvendor\nSOC := testchip\nDEVICE_ALIASES := test-alias\n"
                              f"PLATFORM_CONFIG := {soc.relative_to(ROOT)}\ninclude $(PLATFORM_CONFIG)\n"
                              "APPLICATION_MODULES := runtime\nDEVICE_SOURCES := application/runtime/memory.c\n")
            self.assertEqual(config.resolve("test-alias")[1], device.relative_to(ROOT))
            values = config.configuration(device)
            self.assertEqual(values["SOC"], "testchip")
            self.assertEqual(values["PLATFORM_INCLUDES"], "out/tests/build-config/include")
            self.assertEqual(values["XNU_PLATFORM_SOURCES"], "application/ufs/uic.c")
            self.assertNotIn("MT6985", json.dumps(values))
            self.cli("test-new-product", "release", "--dry-run")
            device.write_text(device.read_text().replace("test-alias", "corot"))
            with self.assertRaises(ValueError):
                config.products()

    def test_native_staging_has_no_collisions_or_hidden_board_list(self):
        spec = importlib.util.spec_from_file_location("native", ROOT / "build/xnu-linux.py")
        module = importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
        module.DEVICE_CONFIG = ROOT / "devices/mediatek/xiaomi-corot/device.mk"
        files = module.bootstrap_sources()
        self.assertIn(ROOT / "devices/mediatek/xiaomi-corot/xnu_wifi.c", files)
        outputs = [module.stage_target(p) for p in files if p.suffix in (".c", ".cpp", ".S")]
        self.assertEqual(len(outputs), len(set(outputs)))
        self.assertIn(Path("libkern/yukino/platform_ufs.c"), outputs)
        module.DEVICE_CONFIG = ROOT / "devices/qemu-virt/device.mk"
        with self.assertRaises(ValueError):
            module.bootstrap_sources()


class DependencyInstall(unittest.TestCase):
    def test_required_profiles(self):
        self.assertEqual(dependencies.profiles(["all"]), {"base"})
        self.assertIn("native", dependencies.profiles(["xnu-linux"]))
        self.assertIn("ios", dependencies.profiles(["test"]))
        self.assertEqual(dependencies.profiles([], all_deps=True), set(dependencies.TOOLS))

    def test_auto_install_and_recheck(self):
        with patch.object(dependencies, "missing", side_effect=[{"flex": "flex", "bison": "bison"}, {}]), \
             patch.object(dependencies.platform, "system", return_value="Linux"), \
             patch.object(dependencies.os, "geteuid", return_value=0), \
             patch.object(dependencies.shutil, "which", return_value="/usr/bin/apt-get"), \
             patch.object(dependencies.subprocess, "run") as run:
            dependencies.ensure({"native"})
            self.assertEqual(run.call_args_list[0].args[0], ["apt-get", "update"])
            self.assertEqual(run.call_args_list[1].args[0], ["apt-get", "install", "-y", "--no-install-recommends", "bison", "flex"])
            self.assertTrue(run.call_args_list[1].kwargs["check"])

    def test_check_only_does_not_install(self):
        with patch.object(dependencies, "missing", return_value={"flex": "flex"}), \
             patch.object(dependencies.subprocess, "run") as run:
            with self.assertRaises(ValueError):
                dependencies.ensure({"native"}, install=False)
            run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
