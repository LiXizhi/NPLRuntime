#!/usr/bin/env python3
"""Offline native 430 handoff tests. Run on Windows with Python 3.8+.

    python -B tests/windows/test_apply_waiter.py --waiter build-win64/bin/ParaApplyWaiter.exe

All processes run in disposable installations. The only launcher is a local
argument recorder built with the Windows .NET Framework compiler.
Pass --receipt with the JSON returned by WindowsUpdateHandoffRegression.lua
in "receipt" mode to replay the NPL output through the native helper.
"""

import argparse
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import tempfile
import time
import unittest


RECORDER = r"""
using System;
using System.IO;
using System.Text;
using System.Threading;
class Recorder {
    static int Main(string[] args) {
        if (args.Length == 2 && args[0] == "--hold") {
            for (int i = 0; i < 1500; ++i) {
                if (File.Exists(args[1])) return 0;
                Thread.Sleep(20);
            }
            return 1;
        }
        string root = AppDomain.CurrentDomain.BaseDirectory;
        string data = Environment.CurrentDirectory + "\n" + String.Join("\n", args);
        File.WriteAllText(Path.Combine(root, "argv.tmp"), data, new UTF8Encoding(false));
        File.Move(Path.Combine(root, "argv.tmp"), Path.Combine(root, "argv.txt"));
        return 0;
    }
}
"""


def architecture(waiter):
    image = waiter.read_bytes()
    pe = struct.unpack_from("<I", image, 60)[0]
    machine = struct.unpack_from("<H", image, pe + 4)[0]
    return {0x14C: "x86", 0x8664: "x64"}[machine]


def build_recorder(folder, waiter):
    compiler = Path(os.environ["WINDIR"]) / "Microsoft.NET/Framework/v4.0.30319/csc.exe"
    arch = architecture(waiter)
    (folder / "Recorder.cs").write_text(RECORDER, encoding="ascii")
    subprocess.run([compiler, "/nologo", "/target:winexe", "/platform:" + arch, "Recorder.cs"],
                   cwd=folder, check=True, timeout=30, creationflags=subprocess.CREATE_NO_WINDOW)
    return folder / "Recorder.exe"


def eventually(predicate, message, timeout=5):
    end = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() > end:
            raise AssertionError(message)
        time.sleep(0.02)


class HandoffTests(unittest.TestCase):
    waiter = None

    @classmethod
    def setUpClass(cls):
        if os.name != "nt" or not cls.waiter:
            raise unittest.SkipTest("requires Windows and --waiter")
        temp = tempfile.TemporaryDirectory(prefix="waiter-tests-")
        cls.addClassCleanup(temp.cleanup)
        cls.base = Path(temp.name)
        cls.recorder = build_recorder(cls.base, cls.waiter)

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="\u4e2d\u6587 \u5b89\u88c5 ", dir=self.base))
        self.exe = self.root / "ParaApplyWaiter.exe"
        shutil.copyfile(self.waiter, self.exe)
        self.launcher = self.root / "Recorder.exe"
        shutil.copyfile(self.recorder, self.launcher)
        self.receipt = self.root / "argv.txt"
        self.log = self.root / "auto_update_log.txt"
        self.world = self.root / "worlds/old/worldconfig.txt"
        self.world.parent.mkdir(parents=True)
        self.world.write_bytes(b"original")
        self.world.chmod(stat.S_IREAD)
        self.other = self.root / "caches/x86/430applyCmd.txt"
        self.other.parent.mkdir(parents=True)
        self.other.write_bytes(b"other channel")
        self.shared = self.root / "caches/430applyCmd.txt"

    def tearDown(self):
        self.assertEqual(self.world.read_bytes(), b"original")
        self.assertTrue(self.world.stat().st_file_attributes & stat.FILE_ATTRIBUTE_READONLY)
        self.assertEqual(self.other.read_bytes(), b"other channel")
        if self.command != self.shared:
            self.assertEqual(self.shared.read_bytes(), b"stale")

    def prepare(self, split=False, absolute=False):
        cache = "caches/x64/" if split else "caches/"
        folder = self.root / cache
        payload = folder / "1.2.3/main.pkg.p"
        payload.parent.mkdir(parents=True)
        payload.write_bytes(b"payload")
        self.command = folder / "430applyCmd.txt"
        self.manifest = folder / "430apply.manifest"
        self.version = folder / "430applyVer.txt"
        self.version.write_bytes(b"ver=1.2.3\n")
        self.manifest.write_bytes((
            "https://test.invalid/coredownload/1.2.3/update2/main.pkg.p,0123456789abcdef0123456789abcdef,7.p"
            f"|{cache}1.2.3/main.pkg.p|main.pkg.p|false|true").encode("ascii"))
        prefix = folder.as_posix() + "/" if absolute else cache
        self.args = ["isFixMode=false", f"applyManifestFile={prefix}430apply.manifest",
                     f"applyVerFile={prefix}430applyVer.txt"]
        self.options = ["launcherExe=Recorder.exe"]
        if split:
            self.shared.write_bytes(b"stale")
            self.options.append("cmdFile=" + cache + self.command.name)
            self.args += ["430storagePath=" + cache, "updateArchitecture=x64", "updateAppId=home-x64"]
        params = [arg.replace("=", '="', 1) + '"' if arg.startswith(("apply", "430")) else arg
                  for arg in self.args]
        self.command.write_bytes(" ".join(params).encode("utf-8"))
        self.markers = {p: p.read_bytes() for p in (self.command, self.manifest, self.version)}

    def hold(self, name):
        # Even the engine-named sentinel is a copy of the local recorder.
        exe = self.root / name
        shutil.copyfile(self.recorder, exe)
        release = self.root / (name + ".release")
        child = subprocess.Popen([exe, "--hold", release.name], cwd=self.root,
                                 creationflags=subprocess.CREATE_NO_WINDOW)

        def finish():
            release.touch()
            self.assertEqual(child.wait(5), 0)

        self.addCleanup(finish)
        return child, release

    def invoke(self, success, change=None, timeout=False):
        pid = 0
        if change or timeout:
            child, release = self.hold("Pending.exe")
            pid = child.pid
        flags = [f"waitPid={pid}", "waitTimeoutSec=1" if timeout else "waitTimeoutSec=15"]
        started = time.monotonic()
        proc = subprocess.Popen([self.exe, *flags, *self.options], cwd=self.root,
                                env=dict(os.environ, PARAENGINE_NO_CRASH_DIALOG="1"),
                                creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            if change:
                eventually(lambda: self.log.exists() and b"waiting for game process" in self.log.read_bytes(),
                           "waiter never reached the PID wait")
                time.sleep(0.15)  # Keep the target alive through the waiter's first check.
                self.assertIsNone(child.poll())
                self.assertIsNone(proc.poll())
                self.assertFalse(self.receipt.exists())
                change()
                release.touch()
            status = proc.wait(10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        log = self.log.read_bytes() if self.log.exists() else b""
        if timeout:
            self.assertIn(b"waiting for game process", log)
            self.assertGreaterEqual(time.monotonic() - started, 0.9)
            self.assertIsNone(child.poll())
        if not success:
            self.assertTrue(0 < status < 256, (status, log))
            # A child started asynchronously can finish after its parent.
            time.sleep(0.2)
            self.assertFalse(self.receipt.exists(), log)
            return
        self.assertEqual(status, 0, log)
        eventually(self.receipt.exists, "launcher did not run")
        cwd, *argv = self.receipt.read_text(encoding="utf-8").splitlines()
        self.assertTrue(Path(cwd).samefile(self.root), (cwd, self.root))
        self.assertEqual(argv, self.args)
        for path, data in self.markers.items():
            self.assertEqual(path.read_bytes(), data)

    def test_relative(self):
        self.prepare()
        self.invoke(True)

    def test_utf8_split_wait(self):
        self.prepare(split=True, absolute=True)
        other, _ = self.hold("Unrelated.exe")
        self.invoke(True, change=lambda: None)
        self.assertIsNone(other.poll())

    def test_other_client_active(self):
        self.prepare()
        other, _ = self.hold("ParaCraft.mem.exe")
        self.invoke(False)
        self.assertIsNone(other.poll())

    def test_busy_short_root(self):
        import ctypes

        self.prepare()
        short = ctypes.create_unicode_buffer(32768)
        length = ctypes.windll.kernel32.GetShortPathNameW(str(self.root), short, len(short))
        if not 0 < length < len(short) or Path(short.value) == self.root:
            self.skipTest("8.3 aliases are disabled on this volume")
        self.assertTrue(Path(short.value).samefile(self.root))
        self.options.append("rootDir=" + short.value)
        other, _ = self.hold("ParaEngineClient.exe")
        self.invoke(False)
        self.assertIn(b"another client is running", self.log.read_bytes())
        self.assertIsNone(other.poll())

    def test_timeout(self):
        self.prepare()
        self.invoke(False, timeout=True)

    def test_interrupted_wait_and_restart(self):
        self.prepare(split=True, absolute=True)
        child, release = self.hold("Pending.exe")
        proc = subprocess.Popen([self.exe, f"waitPid={child.pid}", *self.options], cwd=self.root,
                                env=dict(os.environ, PARAENGINE_NO_CRASH_DIALOG="1"),
                                creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            eventually(lambda: self.log.exists() and b"waiting for game process" in self.log.read_bytes(),
                       "waiter did not reach the interruption point")
            self.assertIsNone(proc.poll())
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait(5)
        release.touch()
        self.assertEqual(child.wait(5), 0)
        for path, data in self.markers.items():
            self.assertEqual(path.read_bytes(), data)
        self.assertFalse(self.receipt.exists())
        self.invoke(True)

    def test_missing_command(self):
        self.prepare(split=True)
        self.command.unlink()
        self.invoke(False)

    def test_empty_command(self):
        self.prepare()
        self.command.write_bytes(b" \r\n")
        self.invoke(False)

    def test_truncated_command(self):
        self.prepare()
        self.command.write_bytes(b'isFixMode=false applyManifestFile="caches/430apply.manifest"')
        self.invoke(False)

    def test_embedded_nul(self):
        self.prepare()
        self.command.write_bytes(self.command.read_bytes() + b"\0stale")
        self.invoke(False)

    def test_missing_manifest(self):
        self.prepare()
        self.manifest.unlink()
        self.invoke(False)

    def test_missing_version(self):
        self.prepare()
        self.version.unlink()
        self.invoke(False)

    def test_wrong_architecture(self):
        self.prepare(split=True)
        self.command.write_bytes(self.command.read_bytes().replace(b"updateArchitecture=x64", b"updateArchitecture=x86"))
        self.invoke(False)

    def test_legacy_chinese_code_page(self):
        self.prepare(absolute=True)
        line = self.command.read_text(encoding="utf-8")
        try:
            legacy = line.encode("mbcs")
            if legacy.decode("mbcs") != line:
                self.skipTest("Chinese path is not representable in the active code page")
        except UnicodeError:
            self.skipTest("Chinese path is not representable in the active code page")
        self.command.write_bytes(legacy)
        self.markers[self.command] = legacy
        self.invoke(True)

    def test_replace_manifest_during_wait(self):
        self.prepare(split=True)
        fresh = self.root / "replacement"
        fresh.write_bytes(self.manifest.read_bytes())
        self.invoke(False, change=lambda: fresh.replace(self.manifest))

    def test_replace_version_during_wait(self):
        self.prepare(split=True)
        self.invoke(False, change=lambda: self.version.write_bytes(b"ver=1.2.4\n"))

    def test_failed_launch(self):
        self.prepare()
        self.launcher.unlink()
        self.invoke(False)

    def test_withdraw_during_wait(self):
        self.prepare(split=True)
        self.invoke(False, change=self.manifest.unlink)

    def test_replace_during_wait(self):
        self.prepare(split=True)
        changed = self.command.read_bytes().replace(b"home-x64", b"beta-x64")
        self.invoke(False, change=lambda: self.command.write_bytes(changed))


def replay(waiter, source):
    data = json.loads(source.read_text(encoding="utf-8-sig"))
    arch = architecture(waiter)
    cache = f"caches/{arch}/"
    params = f'waitPid=0 launcherExe="ParaCraft.exe" cmdFile="{cache}430applyCmd.txt"'
    if data["params"] != params:
        raise ValueError("unexpected waiter path, PID or architecture")
    expected = ["isFixMode=false", f"applyManifestFile={cache}430apply.manifest",
                f"applyVerFile={cache}430applyVer.txt", f"430storagePath={cache}",
                f"updateArchitecture={arch}", f"updateAppId=home-{arch}-test"]
    with tempfile.TemporaryDirectory(prefix="430 NPL \u4e2d\u6587 ") as folder:
        root = Path(folder)
        helper = root / "ParaApplyWaiter.exe"
        shutil.copyfile(waiter, helper)
        shutil.copyfile(build_recorder(root, waiter), root / "ParaCraft.exe")
        (root / cache).mkdir(parents=True)
        for field, name in (("command", "430applyCmd.txt"), ("manifest", "430apply.manifest"),
                            ("version", "430applyVer.txt")):
            (root / cache / name).write_bytes(data[field].encode("utf-8"))
        subprocess.run(f'"{helper}" {params}', executable=str(helper), cwd=root, timeout=10,
                       creationflags=subprocess.CREATE_NO_WINDOW, check=True,
                       env=dict(os.environ, PARAENGINE_NO_CRASH_DIALOG="1"))
        receipt = root / "argv.txt"
        eventually(receipt.exists, "NPL handoff did not reach recorder")
        cwd, *actual = receipt.read_text(encoding="utf-8").splitlines()
        if not Path(cwd).samefile(root) or actual != expected:
            raise AssertionError((cwd, actual))
        print("PASS NPL handoff", arch, *actual)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--waiter", type=Path, required=True)
    parser.add_argument("--receipt", type=Path)
    args = parser.parse_args()
    HandoffTests.waiter = args.waiter.resolve(strict=True)
    if args.receipt:
        replay(HandoffTests.waiter, args.receipt)
    else:
        unittest.main(argv=[__file__], verbosity=2)
