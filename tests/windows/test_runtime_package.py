"""Synthetic, non-executable fixtures for check_runtime_package.py."""
from argparse import Namespace
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

from check_runtime_package import PE, audit, build_info


def fixture(arch="x64", normal=None, delayed=None, legacy=False):
    """Minimal headers and one synthetic section. There is no executable code."""
    x86 = arch == "x86"
    data = bytearray(1024)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 64)
    data[64:68] = b"PE\0\0"
    struct.pack_into("<HH", data, 68, 0x14C if x86 else 0x8664, 1)
    struct.pack_into("<H", data, 84, 240)
    opt = 88
    struct.pack_into("<H", data, opt, 0x10B if x86 else 0x20B)
    struct.pack_into("<I", data, opt + 60, 512)
    dirs = opt + (96 if x86 else 112)
    struct.pack_into("<I", data, dirs - 4, 16)
    struct.pack_into("<III", data, opt + 240 + 12, 0x1000, 512, 512)
    if normal:
        struct.pack_into("<II", data, dirs + 8, 0x1000, 40)
        struct.pack_into("<I", data, 512 + 12, 0x1100)
        data[768:768 + len(normal)] = normal
    if delayed:
        struct.pack_into("<II", data, dirs + 13 * 8, 0x1040, 64)
        base = 0x400000 if legacy else 0
        struct.pack_into("<I", data, opt + 28, base)
        struct.pack_into("<II", data, 576, 0 if legacy else 1, 0x1180 + base)
        data[896:896 + len(delayed)] = delayed
    return data


def named_imports(arch, names, module=b"KERNEL32.DLL", delayed=False, iat_only=False):
    data = fixture(arch, delayed=module) if delayed else fixture(arch, normal=module)
    thunk = struct.Struct("<I" if arch == "x86" else "<Q")
    if delayed:
        struct.pack_into("<I", data, 576 + 16, 0x1080)
    else:
        struct.pack_into("<I", data, 512, 0 if iat_only else 0x1080)
        struct.pack_into("<I", data, 512 + 16, 0x1080)
    cursor = 800
    for i, name in enumerate(names):
        if isinstance(name, int):
            value = (1 << (8 * thunk.size - 1)) | name
        else:
            value = 0x1000 + cursor - 512
            data[cursor + 2:cursor + 2 + len(name)] = name
            cursor += (len(name) + 4) & ~1
        thunk.pack_into(data, 640 + i * thunk.size, value)
    return data


class RuntimePackageTests(unittest.TestCase):
    def setUp(self):
        temp = TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.client = self.root / "ParaEngineClient.exe"
        self.client.write_bytes(fixture())
        self.args = Namespace(directory=self.root, arch="x64", mode="release", build_dir=None,
                              expect_toolset=None, client_dll="off", physics="none",
                              mujoco="off", onnx="off", require=[])

    def test_deferred_imports(self):
        for arch, legacy in (("x64", False), ("x86", False), ("x86", True)):
            image = PE(fixture(arch, b"kernel32.dll", b"PhysicsJolt.DLL", legacy))
            self.assertEqual(image.imports(), ["kernel32.dll"])
            self.assertEqual(image.imports(True), ["physicsjolt.dll"])
        self.client.write_bytes(fixture(normal=b"mujoco.dll", delayed=b"onnxruntime.dll"))
        messages = "\n".join(audit(self.args)["errors"])
        self.assertIn("imports mujoco.dll", messages)
        self.assertIn("delay onnxruntime.dll", messages)

    def test_development_layout(self):
        self.assertFalse(audit(self.args)["errors"])
        (self.root / "bin64").mkdir()
        (self.root / "bin64/ParaEngineClient.dll").write_bytes(fixture("x86"))
        self.assertTrue(audit(self.args)["errors"])
        self.args.mode = "dev"
        result = audit(self.args)
        self.assertFalse(result["errors"])
        self.assertTrue(any("bin64" in warning for warning in result["warnings"]))

    def test_webview_sample_is_dev_only(self):
        self.args.require = ["ParaWebView.dll"]
        (self.root / "ParaWebView.dll").write_bytes(fixture())
        self.assertFalse(audit(self.args)["errors"])
        (self.root / "WebView.EXE").write_bytes(fixture())
        plugins = self.root / "plugins"
        plugins.mkdir()
        (plugins / "webview_d.exe").write_bytes(fixture())
        errors = audit(self.args)["errors"]
        self.assertEqual(len(errors), 2)
        self.assertTrue(all("debug/test/build artifact" in error for error in errors))
        self.args.mode = "dev"
        self.assertFalse(audit(self.args)["errors"])

    def test_win7_imports_opt_in(self):
        for arch in ("x86", "x64"):
            with self.subTest(arch=arch):
                self.args.arch = arch
                self.client.write_bytes(named_imports(arch, [5, b"CreateFile2", b"CopyFile2"]))
                (self.root / "Other.dll").write_bytes(named_imports(
                    arch, [b"GetSystemTimePreciseAsFileTime"], iat_only=True))
                self.args.check_win7_imports = False
                self.assertFalse(audit(self.args)["errors"])
                self.args.check_win7_imports = True
                errors = audit(self.args)["errors"]
                self.assertEqual(len(errors), 2)
                self.assertTrue(any("Other.dll:" in e and "GetSystemTimePreciseAsFileTime" in e for e in errors))
                self.assertTrue(any("ParaEngineClient.exe:" in e and "CopyFile2, CreateFile2" in e for e in errors))

    def test_win7_ignores_delay_loads_and_unrelated_strings(self):
        self.args.check_win7_imports = True
        for data in (named_imports("x64", [b"CopyFile2"], delayed=True),
                     named_imports("x64", [b"EventSetInformation"], module=b"ADVAPI32", delayed=True),
                     named_imports("x64", [b"RoInitialize"], module=b"api-ms-win-core-winrt-l1-1-0.dll", delayed=True),
                     named_imports("x64", [b"CreateFile2"], module=b"vendor.dll"),
                     named_imports("x64", [b"CreateDXGIFactory1"], module=b"DXGI.dll"),
                     named_imports("x64", [6, b"CreateFile2Extra", b"GetSystemTimeAsFileTime"])):
            data[960:969] = b"CopyFile2"
            self.client.write_bytes(data)
            self.assertFalse(audit(self.args)["errors"])

    def test_win7_plugin_imports(self):
        self.args.check_win7_imports = True
        for arch in ("x86", "x64"):
            self.args.arch = arch
            for module, symbol in ((b"ADVAPI32", b"EventSetInformation"), (b"dxgi.dll", b"CreateDXGIFactory2"),
                                   (b"user32.dll", b"GetPointerInfo"), (b"dnsapi.dll", b"DnsQueryEx"),
                                   (b"kernel32.dll", b"GetProcessMitigationPolicy")):
                with self.subTest(arch=arch, module=module):
                    self.client.write_bytes(named_imports(arch, [symbol], module=module, iat_only=True))
                    errors = audit(self.args)["errors"]
                    self.assertEqual(len(errors), 1)
                    self.assertIn(symbol.decode(), errors[0])
                    self.assertIn(module.decode().lower(), errors[0])

    def test_win7_missing_system_dll(self):
        self.args.check_win7_imports = True
        for name in (b"DCOMP.dll", b"api-ms-win-core-path-l1-1-0.dll", b"D3D12.dll"):
            self.client.write_bytes(named_imports("x64", [6], module=name))
            errors = audit(self.args)["errors"]
            self.assertEqual(len(errors), 1)
            self.assertIn(name.decode().lower(), errors[0])
        (self.root / "d3d12.dll").write_bytes(fixture())
        result = audit(self.args)
        self.assertFalse(result["errors"])
        self.assertTrue(any("bundled d3d12.dll" in w for w in result["warnings"]))

    def test_win7_header_versions(self):
        self.args.check_win7_imports = True
        data = fixture()
        struct.pack_into("<HH", data, 88 + 40, 10, 0)
        struct.pack_into("<HH", data, 88 + 48, 6, 1)
        self.client.write_bytes(data)
        result = audit(self.args)
        self.assertFalse(result["errors"])
        self.assertTrue(any("PE OS version" in w for w in result["warnings"]))
        struct.pack_into("<HH", data, 88 + 48, 6, 10)
        (self.root / "d3dcompiler_47.dll").write_bytes(data)
        result = audit(self.args)
        self.assertFalse(result["errors"])
        self.assertTrue(any("subsystem 6.10" in w for w in result["warnings"]))
        self.client.write_bytes(data)
        self.assertTrue(any("subsystem 6.10" in e for e in audit(self.args)["errors"]))
        self.args.check_win7_imports = False
        self.assertFalse(audit(self.args)["errors"])

    def test_client_linker_including_plugins(self):
        self.args.expect_client_linker = "14.44"
        data = fixture()
        struct.pack_into("BB", data, 88 + 2, 14, 44)
        self.client.write_bytes(data)
        (self.root / "d3dcompiler_47.dll").write_bytes(fixture())
        (self.root / "plugins").mkdir()
        cad = self.root / "plugins/nploce.dll"
        cad.write_bytes(data)
        self.assertFalse(audit(self.args)["errors"])
        struct.pack_into("BB", data, 88 + 2, 14, 50)
        cad.write_bytes(data)
        errors = audit(self.args)["errors"]
        self.assertEqual(len(errors), 1)
        self.assertIn("plugins/nploce.dll", errors[0])
        self.assertIn("14.50", errors[0])

    def test_ninja_msvc_toolset(self):
        (self.root / "CMakeCache.txt").write_text("CMAKE_GENERATOR:INTERNAL=Ninja\n")
        compiler = self.root / "CMakeFiles" / "4.4" / "CMakeCXXCompiler.cmake"
        compiler.parent.mkdir(parents=True)
        for version, toolset in (("19.44.35224.0", "v143"), ("19.50.35717.0", "v145"), ("19.99.0", None)):
            compiler.write_text('set(CMAKE_CXX_COMPILER_ID "MSVC")\n'
                                f'set(CMAKE_CXX_COMPILER_VERSION "{version}")\n')
            self.assertEqual(build_info(self.root)["toolset"], toolset)

    def test_invalid_win7_lookup_tables(self):
        self.args.check_win7_imports = True
        for pos, value in ((512, 0x1200), (640, 0x11ff), (640, (1 << 63) | 0x10000)):
            data = named_imports("x64", [b"CreateFileW"])
            struct.pack_into("<Q", data, pos, value)
            self.client.write_bytes(data)
            self.assertTrue(any(e.startswith("ParaEngineClient.exe:") for e in audit(self.args)["errors"]))

    def test_switches_and_corruption(self):
        self.args.physics = "bt"
        plugin = self.root / "PhysicsBT.dll"
        self.assertTrue(audit(self.args)["errors"])
        for invalid in (fixture("x86"), b"MZ", fixture()[:100]):
            plugin.write_bytes(invalid)
            self.assertTrue(audit(self.args)["errors"])
        plugin.write_bytes(fixture())
        self.assertFalse(audit(self.args)["errors"])
        self.client.write_bytes(fixture(normal=b"lua.dll"))
        self.assertTrue(audit(self.args)["errors"])
        (self.root / "lua.dll").write_bytes(fixture())
        self.assertFalse(audit(self.args)["errors"])
        (self.root / "mujoco.dll").write_bytes(fixture())
        self.assertTrue(audit(self.args)["errors"])


if __name__ == "__main__":
    unittest.main()
