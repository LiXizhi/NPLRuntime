"""Synthetic, non-executable fixtures for check_runtime_package.py."""
from argparse import Namespace
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest

from check_runtime_package import PE, audit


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
