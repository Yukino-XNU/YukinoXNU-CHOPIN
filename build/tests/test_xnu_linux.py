#!/usr/bin/env python3
"""Checks for native Linux XNU tooling and its explicit compiler limitation."""
import importlib.util
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]


class LinuxXnuTests(unittest.TestCase):
    def test_patch_scope_order_and_config_validation(self):
        spec = importlib.util.spec_from_file_location("xnu_linux", ROOT / "build/xnu-linux.py")
        builder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(builder)
        directory = ROOT / "out/tests/xnu-patch-scopes"
        directory.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=directory) as temporary:
            root = Path(temporary)
            device = root / "devices/test/phone/device.mk"
            device.parent.mkdir(parents=True)
            device.write_text("SOC_VENDOR := test\nSOC := chip\n")
            shared = root / "platform/common/xnu/8796/0020-shared.patch"
            soc = root / "platform/test/chip/xnu/8796/0001-soc.patch"
            phone = device.parent / "xnu/8796/0001-device.patch"
            for path in (phone, shared, soc):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(path.stem)
            with patch.object(builder, "ROOT", root):
                self.assertEqual(builder.patch_series(device), [shared, soc, phone])
                # Another board using this SoC inherits its patch, not this phone's.
                other = root / "devices/test/other/device.mk"
                other.parent.mkdir(parents=True)
                other.write_text(device.read_text())
                self.assertEqual(builder.patch_series(other), [shared, soc])
                for bad in ("SOC_VENDOR := ../test\nSOC := chip\n",
                            "SOC_VENDOR := $(shell false)\nSOC := chip\n",
                            "SOC_VENDOR := test\nSOC := chip\nSOC := other\n"):
                    device.write_text(bad)
                    with self.assertRaises(ValueError):
                        builder.patch_series(device)
                with self.assertRaises(ValueError):
                    builder.patch_series(root / "outside/device.mk")

    def test_final_console_page_tables(self):
        patch = (ROOT / "platform/common/xnu/8796/0009-final-console-transition.patch").read_text()
        added = "\n".join(line[1:] for line in patch.splitlines() if line.startswith("+") and not line.startswith("+++"))
        start = added.index("static void *\nyukino_console_map(")
        end = added.index("\n}\n#endif", start) + 2
        implementation = added[start:end]
        # The host has no ARM DSB instruction; table accesses/allocator are modeled.
        implementation = implementation.replace('__asm__ volatile("dsb ishst" ::: "memory");',
                                                '__atomic_thread_fence(__ATOMIC_SEQ_CST);')
        harness = (ROOT / "build/tests/xnu_console_map_test.c").read_text().replace("/* mapping implementation */", implementation)
        directory = ROOT / "out/tests/xnu-linux"
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "console-map.c"
        binary = directory / "console-map-test"
        source.write_text(harness)
        env = os.environ.copy()
        env["TMPDIR"] = str(directory)
        for root_index_mask in (7, 2047):
            subprocess.run([os.environ.get("HOST_CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-DROOT_INDEX_MASK=" + str(root_index_mask), "-fsanitize=address,undefined",
                            str(source), "-o", str(binary)], check=True, capture_output=True, env=env)
            for scenario in ("normal", "collision"):
                subprocess.run([str(binary), scenario], check=True, capture_output=True, env=env)

    def test_bootstrap_helpers_use_integer_registers(self):
        spec = importlib.util.spec_from_file_location("target_cc", ROOT / "build/linux/target-cc.py")
        wrapper = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(wrapper)
        directory = ROOT / "out/tests/xnu-linux/libkern/yukino"
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "display.c"
        source.write_bytes((ROOT / "platform/mediatek/MT6985/display.c").read_bytes())
        args = wrapper.arguments(["-O2", "-ffreestanding", "-c", str(source),
                                  "-I" + str(ROOT / "application/include"),
                                  "-I" + str(ROOT / "platform/mediatek/MT6985/include"),
                                  "-o", str(directory / "display.o")])
        self.assertIn("-mgeneral-regs-only", args)
        self.assertIn("-mstrict-align", args)
        self.assertNotIn("-mgeneral-regs-only", wrapper.arguments(["-c", "kernel_math.c"]))
        llvm = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin"
        if not (llvm / "clang").is_file(): self.skipTest("toolchain unavailable")
        subprocess.run([str(llvm / "clang"), *args], check=True, capture_output=True)
        assembly = subprocess.check_output([str(llvm / "llvm-objdump"), "-d", str(directory / "display.o")], text=True)
        self.assertNotRegex(assembly, r"\b[qv][0-9]+\b")

    def test_console_trace_system_instructions_survive_macho(self):
        spec = importlib.util.spec_from_file_location("target_cc", ROOT / "build/linux/target-cc.py")
        wrapper = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(wrapper)
        directory = ROOT / "out/tests/xnu-linux/osfmk/arm64"
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "yukino_trace.c"
        source.write_bytes((ROOT / "application/xnu/kernel_trace.c").read_bytes())
        llvm = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin"
        if not (llvm / "clang").is_file(): self.skipTest("toolchain unavailable")
        obj = directory / "trace.o"
        args = wrapper.arguments(["-O2", "-ffreestanding", "-c", str(source),
                                  "-I" + str(ROOT / "application/include"), "-o", str(obj)])
        subprocess.run([str(llvm / "clang"), *args], check=True, capture_output=True)
        assembly = subprocess.check_output([str(llvm / "llvm-objdump"), "-d", str(obj)], text=True)
        self.assertRegex(assembly, r"at\s+s1e1r")
        self.assertRegex(assembly, r"at\s+s1e1w")
        self.assertGreaterEqual(assembly.count("PAR_EL1"), 2)
        self.assertGreaterEqual(len(__import__("re").findall(r"\bisb\b", assembly)), 4)
        self.assertNotRegex(assembly, r"\b[qv][0-9]+\b")

    def test_smc32_both_object_formats(self):
        directory = ROOT / "out/tests/xnu-linux"
        directory.mkdir(parents=True, exist_ok=True)
        llvm = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin"
        if not (llvm / "clang").is_file(): self.skipTest("toolchain unavailable")
        for target in ("aarch64-none-elf", "arm64-apple-macos13.5"):
            obj = directory / (target + "-smccc.o")
            subprocess.run([str(llvm / "clang"), "--target=" + target, "-c",
                            str(ROOT / "application/arch/arm64/smccc.S"), "-o", str(obj)],
                           check=True, capture_output=True)
            assembly = subprocess.check_output([str(llvm / "llvm-objdump"), "-d", str(obj)], text=True)
            self.assertRegex(assembly, r"smc\s+#0")
            self.assertRegex(assembly, r"stp\s+x19, x30")
            self.assertRegex(assembly, r"ldp\s+x19, x30")
            self.assertIn("lk_smccc_smc64", assembly)
            smc64 = assembly[assembly.index("<" + ("_" if target.startswith("arm64-apple") else "") + "lk_smccc_smc64>:"):]
            self.assertRegex(smc64, r"tbz\s+w0, #(30|0x1e)")
            self.assertRegex(smc64, r"cbz\s+x4")
            self.assertRegex(smc64, r"mov\s+x19, x4")
            self.assertNotRegex(smc64, r"mov\s+[wx][123], [wx]zr")
            for reg in range(4, 8):
                self.assertRegex(smc64, r"mov\s+x" + str(reg) + r", xzr")


    def test_entropy_status_in_both_object_formats(self):
        directory = ROOT / "out/tests/xnu-linux"
        directory.mkdir(parents=True, exist_ok=True)
        llvm = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin"
        if not (llvm / "clang").is_file():
            self.skipTest("Linux XNU toolchain is not installed")
        env = os.environ.copy()
        env["TMPDIR"] = str(directory)
        for target in ("aarch64-none-elf", "arm64-apple-macos13.5"):
            with self.subTest(target=target):
                obj = directory / (target + "-entropy.o")
                subprocess.run([str(llvm / "clang"), "--target=" + target,
                                "-ffreestanding", "-O2", "-Wall", "-Wextra", "-Werror",
                                "-I" + str(ROOT / "application/include"), "-c",
                                str(ROOT / "application/entropy/arm64.c"), "-o", str(obj)],
                               check=True, env=env, capture_output=True)
                assembly = subprocess.check_output([str(llvm / "llvm-objdump"), "-d", str(obj)], text=True)
                self.assertIn("RNDRRS", assembly)
                self.assertRegex(assembly, r"cset\s+w[0-9]+, ne")

    def test_allocator_pointer_assertions(self):
        compiler = ROOT / "build/tools/llvm/usr/lib/llvm-18/bin/clang"
        if not compiler.is_file():
            self.skipTest("Linux XNU toolchain is not installed")
        source = ROOT / "build/tests/xnu_compiler_compat.c"
        env = os.environ.copy()
        directory = ROOT / "out/tests/xnu-linux"
        directory.mkdir(parents=True, exist_ok=True)
        env["TMPDIR"] = str(directory)
        for language in ("c", "c++"):
            with self.subTest(language=language):
                args = [str(compiler), "-x", language, "-fsyntax-only", "-Wall", "-Wextra", "-Werror",
                        "-DYUKINO_EXPERIMENTAL_CLANG=1", str(source)]
                result = subprocess.run(args, capture_output=True, env=env)
                self.assertEqual(result.returncode, 0, result.stderr.decode())
                rejected = subprocess.run([*args, "-DYUKINO_EXPECT_TYPE_MISMATCH=1"], capture_output=True, env=env)
                self.assertNotEqual(rejected.returncode, 0)
                self.assertIn(b"must reject mismatched types", rejected.stderr)
        rejected = subprocess.run([str(compiler), "-fsyntax-only", str(source)], capture_output=True, env=env)
        self.assertNotEqual(rejected.returncode, 0)
        self.assertIn(b"explicit build selection", rejected.stderr)

    def test_plist_roundtrip_and_rejection(self):
        directory = ROOT / "out/tests/xnu-linux"
        directory.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=directory) as temporary:
            path = Path(temporary) / "symbolsets.plist"
            data = {"Unicode": "YukinoXNU 引导", "Values": [1, True, b"\x00\xff"]}
            path.write_bytes(plistlib.dumps(data))
            tool = ["python3", str(ROOT / "build/linux/plutil.py")]
            subprocess.run([*tool, "-lint", "-s", str(path)], check=True)
            subprocess.run([*tool, "-convert", "binary1", "-s", str(path)], check=True)
            self.assertTrue(path.read_bytes().startswith(b"bplist00"))
            self.assertEqual(plistlib.loads(path.read_bytes()), data)
            subprocess.run([*tool, "-convert", "xml1", "-s", str(path)], check=True)
            self.assertEqual(plistlib.loads(path.read_bytes()), data)
            invalid = b"<plist><dict><key>bad</key></dict></plist>"
            path.write_bytes(invalid)
            rejected = subprocess.run([*tool, "-convert", "binary1", str(path)], capture_output=True)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertEqual(path.read_bytes(), invalid)

    def test_host_and_target_separation(self):
        def module(filename):
            spec = importlib.util.spec_from_file_location("wrapper", ROOT / "build/linux" / filename)
            result = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(result)
            return result
        host = module("host-cc.py").arguments(["-c", "host.c", "-isysroot", "/sdk", "-mmacosx-version-min=13.5"])
        self.assertNotIn("-isysroot", host)
        self.assertFalse(any(argument.startswith("--target=") for argument in host))
        target = module("target-cc.py").arguments(["-c", "kernel.cpp", "-nostdinc"])
        self.assertIn("--target=arm64-apple-macos13.5", target)
        self.assertIn("-DYUKINO_EXPERIMENTAL_CLANG=1", target)
        self.assertIn("-disable-atexit-based-global-dtor-lowering", target)
        self.assertFalse(any(argument.startswith("--ld-path=") for argument in target))


if __name__ == "__main__":
    unittest.main()
