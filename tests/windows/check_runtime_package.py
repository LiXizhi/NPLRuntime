#!/usr/bin/env python3
"""Read-only Windows client package audit. Python 3.9+, no external SDK or tools.

Run from the NPLRuntime repository, for example
    python tests/windows/check_runtime_package.py build-win64/bin --mode dev \
        --arch x64 --mujoco off --onnx off --physics both --build-dir build-win64
    python tests/windows/check_runtime_package.py C:/stage --mode release \
        --arch x64 --client-dll on --mujoco on --onnx on --physics both \
        --build-dir C:/build --expect-toolset v145 --require ParaWebView.dll --json

The input is an unpacked directory. No input DLLs are loaded or modified.
Release scans the full tree. Dev scans root files and plugins, allowing build
tools and reporting stale files as warnings. Static checks cannot establish
the minimum supported OS, signature validity, or actual runtime module paths.
--check-win7-imports screens only known incompatible named imports from
kernel32.dll. It skips delay loads and cannot certify Windows 7 compatibility.
"""

import argparse
import hashlib
import json
import mmap
from pathlib import Path
import re
import struct
import sys


ARCH = {0x014C: "x86", 0x8664: "x64", 0xAA64: "arm64"}
OPTIONAL = {"mujoco.dll", "onnxruntime.dll", "physicsjolt.dll"}
LOCAL_IMPORTS = {"lua.dll", "libcurl.dll", "parasqlite.dll", "parawebview.dll", "caudioengine.dll",
                 "paraengineclient.dll", "physicsbt.dll"}
TOOLS = {"buildvm.exe", "minilua.exe", "embed-resource.exe", "parafxc.exe"}
WIN7_INCOMPATIBLE = {"CreateFile2", "CopyFile2", "GetSystemTimePreciseAsFileTime"}


class PE:
    """Inspect PE headers, version resource and ordinary/delay imports in place."""

    def __init__(self, data):
        self.data = data
        if data[:2] != b"MZ":
            raise ValueError("missing DOS header")
        nt = self.u32(60)
        if data[nt:nt + 4] != b"PE\0\0":
            raise ValueError("missing PE signature")
        self.arch = ARCH.get(self.u16(nt + 4), "unknown")
        self.opt = opt = nt + 24
        opt_size = self.u16(nt + 20)
        magic = self.u16(opt)
        if magic not in (0x10B, 0x20B) or (magic == 0x10B) != (self.arch == "x86"):
            raise ValueError("invalid machine or incompatible PE32/PE32+ header")
        self.base = self.u32(opt + 28) if magic == 0x10B else struct.unpack_from("<Q", data, opt + 24)[0]
        self.header_size = self.u32(opt + 60)
        self.dirs = opt + (96 if magic == 0x10B else 112)
        self.count = self.u32(self.dirs - 4)
        if self.dirs + self.count * 8 > opt + opt_size:
            raise ValueError("invalid PE data directory size")
        self.sections = [struct.unpack_from("<III", data, opt + opt_size + 40 * i + 12)
                         for i in range(self.u16(nt + 6))]

    def u16(self, offset):
        return struct.unpack_from("<H", self.data, offset)[0]

    def u32(self, offset):
        return struct.unpack_from("<I", self.data, offset)[0]

    def directory(self, index):
        if index >= self.count:
            return 0, 0
        return struct.unpack_from("<II", self.data, self.dirs + index * 8)

    def offset(self, rva, size=1):
        if 0 <= rva and rva + size <= min(len(self.data), self.header_size):
            return rva
        for start, length, raw in self.sections:
            if start <= rva and rva + size <= start + length:
                pos = raw + rva - start
                if pos + size <= len(self.data):
                    return pos
        raise ValueError(f"unmapped RVA {rva:#x}")

    def _import_name(self, rva, hint=0):
        text = self.offset(rva, hint + 1) + hint
        end = self.data.find(b"\0", text, text + 4096)
        if end <= text:
            raise ValueError("invalid import name")
        self.offset(rva, hint + end - text + 1)  # Terminator must also be mapped.
        return self.data[text:end].decode("ascii")

    def _import_descriptors(self, delay):
        rva, size = self.directory(13 if delay else 1)
        if not rva and not size:
            return
        if not rva or not size:
            raise ValueError("invalid import directory")
        width = 32 if delay else 20
        for i in range(min(size // width, 65536)):
            pos = self.offset(rva + i * width, width)
            if not any(self.data[pos:pos + width]):
                return
            name = self.u32(pos + (4 if delay else 12))
            if delay and not self.u32(pos) & 1:  # legacy VA descriptor
                name -= self.base
            if name <= 0:
                raise ValueError("invalid import name pointer")
            yield self._import_name(name).lower(), pos
        raise ValueError("unterminated import directory")

    def imports(self, delay=False):
        return sorted({name for name, _ in self._import_descriptors(delay)})

    def win7_imports(self):
        thunk = struct.Struct("<I" if self.arch == "x86" else "<Q")
        ordinal = 1 << (8 * thunk.size - 1)
        found = set()
        for module, pos in self._import_descriptors(False):
            if module.replace("\\", "/").split("/")[-1] not in ("kernel32.dll", "kernel32"):
                continue
            # OriginalFirstThunk may be absent. Use the on-disk IAT in that case.
            table = self.u32(pos) or self.u32(pos + 16)
            if not table:
                raise ValueError("missing kernel32 import lookup table")
            for i in range(65536):
                entry = self.offset(table + i * thunk.size, thunk.size)
                value, = thunk.unpack_from(self.data, entry)
                if not value:
                    break
                if value & ordinal:
                    if value & ~(ordinal | 0xffff):
                        raise ValueError("invalid kernel32 import ordinal")
                    continue
                name = self._import_name(value, hint=2)
                if name in WIN7_INCOMPATIBLE:
                    found.add(name)
            else:
                raise ValueError("unterminated kernel32 import lookup table")
        return sorted(found)

    def version(self):
        # RT_VERSION -> resource name -> language -> VS_VERSION_INFO
        root, size = self.directory(2)
        if not root or not size:
            return None
        entry = 0
        for depth in range(3):
            pos = self.offset(root + entry, 16)
            for index in range(self.u16(pos + 12) + self.u16(pos + 14)):
                child = self.offset(root + entry + 16 + index * 8, 8)
                if depth == 0 and self.u32(child) != 16:
                    continue
                dest = self.u32(child + 4)
                if bool(dest & 0x80000000) != (depth < 2):
                    raise ValueError("malformed version resource")
                entry = dest & 0x7FFFFFFF
                break
            else:
                return None
        info = self.offset(root + entry, 16)
        pos = self.offset(self.u32(info), self.u32(info + 4))
        key = "VS_VERSION_INFO\0".encode("utf-16le")
        fixed = (pos + 6 + len(key) + 3) & ~3
        if (self.data[pos + 6:pos + 6 + len(key)] != key or self.u16(pos + 2) < 16
                or self.u32(fixed) != 0xFEEF04BD):
            return None
        ms, ls = struct.unpack_from("<II", self.data, fixed + 8)
        return f"{ms >> 16}.{ms & 65535}.{ls >> 16}.{ls & 65535}"

    def record(self):
        def pair(at):
            return f"{self.u16(self.opt + at)}.{self.u16(self.opt + at + 2)}"

        return dict(arch=self.arch, linker=f"{self.data[self.opt + 2]}.{self.data[self.opt + 3]}",
                    os=pair(40), subsystem=pair(48), version=self.version(),
                    imports=self.imports(), delay=self.imports(True),
                    sha256=hashlib.sha256(self.data).hexdigest())


def build_info(directory):
    # Read generated files as text. Never execute a CMake file from the input.
    cache = (directory / "CMakeCache.txt").read_text(encoding="utf-8")
    opts = dict(re.findall(r"^(\w+):\w+=(.*)$", cache, re.M))
    compiler_files = list((directory / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake"))
    compiler = max(compiler_files, key=lambda path: path.stat().st_mtime, default=None)
    found = {}
    if compiler:
        contents = compiler.read_text(encoding="utf-8")
        found = dict(re.findall(r'set\(CMAKE_CXX_COMPILER_(\w+) "([^"]*)"\)', contents))
    project = directory / "Platform" / "Windows" / "WindowsApplication.vcxproj"
    text = project.read_text(encoding="utf-8") if project.is_file() else ""

    def read(pattern):
        match = re.search(pattern, text)
        return match.group(1) if match else None

    info = dict(generator=opts.get("CMAKE_GENERATOR"),
                toolset=read(r"<PlatformToolset>([^<]+)") or opts.get("CMAKE_GENERATOR_TOOLSET") or None,
                compiler=found.get("ID"), version=found.get("VERSION"),
                arch=found.get("ARCHITECTURE_ID") or opts.get("CMAKE_GENERATOR_PLATFORM"),
                sdk=read(r"<WindowsTargetPlatformVersion>([^<]+)"), winnt=read(r"_WIN32_WINNT=(\w+)"))
    info["switches"] = {key: opts.get(key) for key in (
        "PARAENGINE_CLIENT_DLL", "NPLRUNTIME_PHYSICS", "NPLRUNTIME_PHYSICS_BT", "NPLRUNTIME_PHYSICS_JOLT",
        "NPLRUNTIME_MUJOCO", "NPLRUNTIME_ONNXRUNTIME", "NPLRUNTIME_PREBUILT_MUJOCO_REQUIRES_AVX",
        "MUJOCO_ENABLE_AVX", "MUJOCO_ENABLE_AVX_INTRINSICS", "NPLRUNTIME_ONNX_REQUIRES_AVX")}
    return info


def audit(args):
    root = args.directory.resolve()
    dev = args.mode == "dev"
    errors, warnings, records, build = [], [], {}, {}
    stale = warnings if dev else errors
    report = dict(mode=args.mode, root=str(root), arch=args.arch, build=build,
                  files=records, errors=errors, warnings=warnings)
    if not root.is_dir():
        errors.append(f"not a directory: {root}")
        return report
    if root.name.lower() == "bin64" or (root / "bin64").exists():
        stale.append("bin64 layout or residual bin64/ directory; verify runtime module paths")
    if args.build_dir:
        try:
            build.update(build_info(args.build_dir))
        except (OSError, UnicodeError) as exc:
            errors.append(f"build metadata: {exc}")
        arch = (build.get("arch") or "").lower()
        if {"win32": "x86", "amd64": "x64"}.get(arch, arch) != args.arch:
            errors.append(f"build architecture {arch or 'unknown'} does not match {args.arch}")
    if not build.get("toolset") or not build.get("version"):
        warnings.append("compiler/toolset unverified; supply the corresponding --build-dir")
    if args.expect_toolset and build.get("toolset") != args.expect_toolset:
        errors.append(f"expected toolset {args.expect_toolset}, got {build.get('toolset')}")
    opts = build.get("switches", {})
    expected = {"mujoco.dll": args.mujoco == "on", "onnxruntime.dll": args.onnx == "on",
                "physicsbt.dll": args.physics in ("both", "bt"),
                "physicsjolt.dll": args.physics in ("both", "jolt")}
    if args.client_dll != "auto":
        expected["paraengineclient.dll"] = args.client_dll == "on"
    elif opts.get("PARAENGINE_CLIENT_DLL"):
        expected["paraengineclient.dll"] = opts["PARAENGINE_CLIENT_DLL"] == "ON"
    elif not dev:
        warnings.append("client DLL layout unverified; set --client-dll on or off")
    for library, option in (("mujoco.dll", "NPLRUNTIME_MUJOCO"), ("onnxruntime.dll", "NPLRUNTIME_ONNXRUNTIME"),
                            ("physicsbt.dll", "NPLRUNTIME_PHYSICS_BT"), ("physicsjolt.dll", "NPLRUNTIME_PHYSICS_JOLT"),
                            ("paraengineclient.dll", "PARAENGINE_CLIENT_DLL")):
        if opts.get(option) and library in expected:
            enabled = opts[option] in ("ON", "TRUE", "1")
            if library.startswith("physics") and opts.get("NPLRUNTIME_PHYSICS") == "OFF":
                enabled = False
            if enabled != expected[library]:
                errors.append(f"{option}={opts[option]} contradicts requested {library} setting")
    expected["paraengineclient.exe"] = True
    for name in args.require:
        if expected.get(name.lower()) is False:
            errors.append(f"incompatible requirements for {name}")
        expected[name.lower()] = True
    report["expected"] = expected

    if dev:
        paths = list(root.iterdir())
        for path in list(paths):
            if path.name.lower() == "plugins" and path.is_dir():
                paths.extend(path.rglob("*"))
    else:
        paths = root.rglob("*")
    present, needed = set(), set()
    for path in sorted(paths):
        if path.suffix.lower() not in (".dll", ".exe") or not path.is_file():
            continue
        relative = path.relative_to(root).as_posix()
        name = path.name.lower()
        if name in TOOLS or name.startswith("test_") or name.endswith("test.exe") or name.endswith(("_d.exe", "_d.dll")):
            if dev:
                continue
            errors.append(f"{relative}: debug/test/build artifact in release")
        if path.parent == root:
            present.add(name)
            if expected.get(name) is False:
                stale.append(f"{relative}: unexpected or disabled module")
        elif name in expected:
            stale.append(f"{relative}: client module outside root")
        try:
            with path.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                image = PE(data)
                item = records[relative] = image.record()
                if getattr(args, "check_win7_imports", False):
                    incompatible = image.win7_imports()
                    if incompatible:
                        errors.append(f"{relative}: kernel32.dll imports unavailable on Windows 7: {', '.join(incompatible)}")
        except (ValueError, struct.error, OSError) as exc:
            errors.append(f"{relative}: {exc}")
            continue
        if item["arch"] != args.arch:
            errors.append(f"{relative}: expected {args.arch}, found {item['arch']}")
        for kind in ("imports", "delay"):
            for imported in item[kind]:
                module = imported.replace("\\", "/").split("/")[-1].replace("_d.dll", ".dll")
                if module in OPTIONAL:
                    errors.append(f"{relative}: {kind} {imported} bypasses deferred capability check")
                if module in expected and not expected[module]:
                    errors.append(f"{relative}: {kind} disabled {imported}")
                if module in LOCAL_IMPORTS:
                    needed.add(module)
    for name in sorted(needed - present):
        errors.append(f"imported client dependency absent from root: {name}")
    for name, enabled in expected.items():
        if enabled and name not in present:
            errors.append(f"missing required root module {name}")
    if args.build_dir and "paraengineclient.dll" in expected:
        host = "ParaEngineClient.dll" if expected["paraengineclient.dll"] else "ParaEngineClient.exe"
        source = args.build_dir / "bin" / host
        staged = next((info for path, info in records.items() if path.lower() == host.lower()), None)
        if source.is_file() and staged:
            try:
                with source.open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as data:
                    build["host_sha256"] = hashlib.sha256(data).hexdigest()
                if staged["sha256"] != build["host_sha256"]:
                    warnings.append(f"{host} differs from supplied build; verify signing and build provenance")
            except (OSError, ValueError) as exc:
                errors.append(f"build host: {exc}")
        else:
            warnings.append(f"cannot match build metadata to {host}")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--mode", choices=("dev", "release"), required=True)
    parser.add_argument("--arch", choices=ARCH.values(), required=True)
    for name in ("mujoco", "onnx"):
        parser.add_argument("--" + name, choices=("on", "off"), required=True)
    parser.add_argument("--physics", choices=("none", "both", "bt", "jolt"), required=True)
    parser.add_argument("--client-dll", choices=("auto", "on", "off"), default="auto")
    parser.add_argument("--require", action="append", default=[], metavar="NAME", help="additional required root EXE or DLL")
    parser.add_argument("--build-dir", type=Path)
    parser.add_argument("--expect-toolset")
    parser.add_argument("--check-win7-imports", action="store_true",
                        help="flag known Windows 7 incompatible static kernel32.dll imports")
    parser.add_argument("--json", action="store_true")
    args = parser.parse_args()
    report = audit(args)
    status = "FAIL" if report["errors"] else "PASS"
    if args.json:
        print(json.dumps(dict(status=status, **report), indent=2))
    else:
        print(f"{args.mode} {args.arch} {report['root']}")
        print("Build metadata", json.dumps(report["build"]))
        print("Expected modules", json.dumps(report.get("expected", {})))
        for path, item in report["files"].items():
            print(path, item["arch"], "file", item["version"] or "-", "linker", item["linker"],
                  "OS", item["os"], "subsystem", item["subsystem"], "SHA256", item["sha256"])
            print("  imports", ", ".join(item["imports"]) or "-")
            print("  delay", ", ".join(item["delay"]) or "-")
        for key in ("warnings", "errors"):
            for message in report[key]:
                print(key.upper(), message)
        print(status, f"{args.mode} static checks, {len(report['files'])} images, {len(report['warnings'])} warnings")
    return bool(report["errors"])


if __name__ == "__main__":
    sys.exit(main())
