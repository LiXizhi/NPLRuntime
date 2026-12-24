#!/usr/bin/env python3
"""Exercise the real WARP removal test under CPU contention on Windows.

    python tests/windows/stress_warp_removal.py build-win64 --runs 120

Use a separate process and working directory per removal. A crash can occur
during teardown, after the render test has already observed device loss.
"""

import argparse
import ctypes
import multiprocessing
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def contend(stop):
    # Bound the lifetime even if the runner exits unexpectedly.
    deadline = time.monotonic() + 180
    while not stop.is_set() and time.monotonic() < deadline:
        sum(range(50000))


def run_once(exe, index):
    with tempfile.TemporaryDirectory(prefix="warp-removal-") as folder:
        result = subprocess.run(
            [exe, "--test-device-removed", "--d3d12-warp"], cwd=folder,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60,
        )
        if result.returncode == 77:
            return "unsupported"
        if result.returncode:
            return f"run {index}: exit 0x{result.returncode & 0xffffffff:08X}, {result.stdout!r}"
        log = Path(folder, "graphics-device-lost.txt")
        data = log.read_bytes() if log.is_file() else b""
        if b"D3D12 device lost:" not in data or b"WARP=1" not in data:
            return f"run {index}: missing WARP device-loss diagnostic, {data!r}"
        return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--runs", type=int, default=30)
    parser.add_argument("--mask", type=lambda s: int(s, 0),
                        help="up to four allowed logical processors, e.g. 0xf0")
    args = parser.parse_args()
    exe = (args.build / "bin" / "test_d3d12_dynamic_buffer.exe").resolve()
    if sys.platform != "win32" or not exe.is_file() or args.runs < 1:
        parser.error("requires Windows, a built test_d3d12_dynamic_buffer.exe and positive --runs")

    # Only the runner and its children share this affinity. Leave the rest of
    # the machine free instead of saturating every logical processor.
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    process = ctypes.c_void_p(-1)
    allowed, system = ctypes.c_size_t(), ctypes.c_size_t()
    if not kernel.GetProcessAffinityMask(process, ctypes.byref(allowed), ctypes.byref(system)):
        raise ctypes.WinError(ctypes.get_last_error())
    bits = [1 << i for i in range(allowed.value.bit_length()) if allowed.value & (1 << i)]
    mask = sum(bits[:4]) if args.mask is None else args.mask
    if mask <= 0 or mask & ~allowed.value or bin(mask).count("1") > 4:
        parser.error("--mask must select one to four available logical processors")
    if not kernel.SetProcessAffinityMask(process, ctypes.c_size_t(mask)):
        raise ctypes.WinError(ctypes.get_last_error())

    stop = multiprocessing.Event()
    workers = []
    try:
        for _ in range(bin(mask).count("1")):
            worker = multiprocessing.Process(target=contend, args=(stop,))
            worker.start()
            workers.append(worker)
        with ThreadPoolExecutor(max_workers=3) as pool:
            for start in range(1, args.runs + 1, 3):
                batch = range(start, min(start + 3, args.runs + 1))
                results = list(pool.map(lambda i: run_once(exe, i), batch))
                if any(results):
                    print(*filter(None, results), sep="\n", file=sys.stderr)
                    return 77 if start == 1 and all(r == "unsupported" for r in results) else 1
                if not all(worker.is_alive() for worker in workers):
                    raise RuntimeError("CPU load ended before the test completed")
    finally:
        stop.set()
        for worker in workers:
            worker.join()
        if not kernel.SetProcessAffinityMask(process, allowed):
            raise ctypes.WinError(ctypes.get_last_error())
    print(f"{exe}: {args.runs} removals passed, CPU mask {mask:#x}, concurrency 3")
    return 0


if __name__ == "__main__":
    sys.exit(main())
