"""Run the Windows single-directory callback benchmark in fresh processes."""

import argparse
import csv
import io
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import tempfile


def measure(exe, cwd, env):
    result = subprocess.run([exe, "--bench-single"], cwd=cwd, env=env, timeout=40,
                            capture_output=True, text=True, errors="replace")
    if result.returncode:
        raise RuntimeError(f"{exe}: {result.returncode}, {result.stderr} {result.stdout[-400:]}")
    rows = list(csv.DictReader(io.StringIO(result.stdout)))
    # Fail closed on a bad run, including old binaries that ignore the flag.
    if not rows or "callback_us" not in rows[0]:
        raise ValueError(f"{exe} does not support --bench-single")
    expected = {(phase, trial, batch, index)
                for phase, trials, batches, size in (
                    ("first", 1, 1, 12), ("restart", 8, 1, 12),
                    ("burst", 1, 16, 32), ("paced", 1, 16, 1))
                for trial in range(trials) for batch in range(batches) for index in range(size)}
    for row in rows:
        expected.remove((row["phase"], int(row["trial"]), int(row["batch"]), int(row["index"])))
    if expected:
        raise ValueError(f"Missing {len(expected)} observations")
    return rows


def percentiles(values):
    data = sorted(values)
    return {f"p{p}": round(data[math.ceil(len(data) * p / 100) - 1], 3) for p in (50, 95, 99)}


def summarize(samples):
    report = {}
    for label in ("first", "first_file", "first_rest", "restart", "burst", "paced"):
        group = [r for r in samples if r["phase"] == label or
                 (r["phase"] == "first" and label == ("first_file" if r["index"] == "0" else "first_rest"))]
        latency = [float(r["callback_us"]) for r in group]
        # Open and the callback can overlap. Only count positive differences
        # as extra time observed once the writer's open has returned.
        extra = [max(0, float(r["callback_us"]) - float(r["open_us"])) for r in group]
        report[label] = dict(n=len(group), callback_us=percentiles(latency),
                             open_us=percentiles(float(r["open_us"]) for r in group),
                             after_open_us=percentiles(extra), maximum_us=max(latency),
                             over_1ms=sum(t > 1000 for t in latency))
    first = [r for r in samples if r["phase"] == "first"]
    worst = [max(first[i:i+12], key=lambda r: float(r["callback_us"])) for i in range(0, len(first), 12)]
    report["registration_us"] = percentiles(float(r["register_us"]) for r in first[::12])
    report["first_12_max_median_us"] = statistics.median(float(r["callback_us"]) for r in worst)
    report["first_file_slowest_runs"] = sum(r["index"] == "0" for r in worst)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--baseline", type=Path, help="saved test executable with the same benchmark")
    parser.add_argument("--runs", type=int, default=32, help="processes per binary")
    parser.add_argument("--output", type=Path, help="JSON report, also saves raw CSV alongside")
    args = parser.parse_args()
    build = args.build.resolve()
    output = args.output or build / "watch-single.json"
    variants = [("candidate", build / "bin/test_file_system_watcher.exe")]
    if args.baseline:
        variants.insert(0, ("baseline", args.baseline.resolve()))
    if args.runs < 1 or any(not exe.is_file() for _, exe in variants):
        parser.error("expected built Windows test executables and a positive run count")
    env = dict(os.environ, PATH=str(build / "bin") + os.pathsep + os.environ["PATH"])
    samples = {label: [] for label, _ in variants}
    with tempfile.TemporaryDirectory(prefix="watch-bench-", dir=build) as cwd:
        for run in range(args.runs):
            # AB, BA, AB, BA reduces sensitivity to background load and disk warmup.
            for label, exe in (reversed(variants) if run % 2 else variants):
                rows = measure(exe, cwd, env)
                samples[label].extend(dict(run=run, **r) for r in rows)
    with output.with_suffix(".csv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=["variant", *samples["candidate"][0]])
        writer.writeheader()
        for label, rows in samples.items():
            writer.writerows(dict(variant=label, **row) for row in rows)
    report = {label: summarize(rows) for label, rows in samples.items()}
    output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    for label, stats in report.items():
        for phase, data in stats.items():
            if isinstance(data, dict) and "callback_us" in data:
                print(label, phase, data["n"], "callback_us", data["callback_us"])


if __name__ == "__main__":
    main()
