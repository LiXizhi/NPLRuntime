"""Summarize paired runs without pooling frames or hiding run-to-run variation."""
import argparse
import json
from pathlib import Path
from statistics import median


def summarize(path):
    records = {}
    runs, scales, backends = set(), set(), set()
    for line in (path / "frames.jsonl").read_text().splitlines():
        row = json.loads(line)
        r, b, n, layout = (row[k] for k in ("run", "backend", "count", "layout"))
        key = (r,b,n,layout)
        if key in records:
            raise ValueError(f"duplicate measurement {key}")
        if row["state"].get("errors"):
            raise ValueError(f"graphics error {key}")
        records[key] = row
        runs.add(r)
        scales.add(layout)
        backends.add(b)
    if not records:
        raise ValueError("no measurements")

    def values(r,b,n):
        empty = records[r,b,0,n]
        full = records[r,b,n,n]
        return [full["p50"],full["p95"],full["p50"]-empty["p50"],full["p95"]-empty["p95"]]

    def display(seq):
        return f"{median(seq):.2f} [{min(seq):.2f}, {max(seq):.2f}]"

    def table(rows):
        print("| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |")
        print("|---|---:|---:|---:|---:|---:|")
        for b, n, runs_data in rows:
            columns = [display(col) for col in zip(*runs_data)]
            print(f"| {b} | {n} | " + " | ".join(columns) + " |")

    data=[]
    differences=[]
    for n in sorted(scales):
        for b in sorted(backends, key=lambda x:(x!="three", x)):
            series = [values(r,b,n) for r in sorted(runs)]
            data.append((b,n,series))
            if "three" in backends and b!="three":
                diff = [[x-y for x,y in zip(measured, values(r,"three",n))]
                        for r,measured in zip(sorted(runs),series)]
                differences.append((b,n,diff))
    print("## Empty courtyard\n")
    print("| Renderer | Camera layout | Empty p50 | Empty p95 |")
    print("|---|---:|---:|---:|")
    for b,n,_ in data:
        empty = [records[r,b,0,n] for r in sorted(runs)]
        columns = [display([row[q] for row in empty]) for q in ("p50", "p95")]
        print(f"| {b} | {n} | " + " | ".join(columns) + " |")
    print()
    print("## Frame intervals\n")
    print(f"Each cell gives the median of {len(runs)} runs in ms, with [minimum, maximum] across runs. "
          "Added time is the paired change in each percentile from the empty courtyard.\n")
    table(data)
    if differences:
        print("\n## Paired differences from Three.js\n")
        print("Positive values indicate slower frames. A range spanning zero has mixed results.\n")
        table(differences)
        print("\n## Timing checks\n")
        print("Each entry counts paired rounds at or below the reference. "
              "All four columns must pass at all sizes. Visual review is separate.\n")
        print("| Renderer | Birds | Total p50 | Total p95 | Added p50 | Added p95 |")
        print("|---|---:|---:|---:|---:|---:|")
        for b,n,deltas in differences:
            passed = [f"{sum(value <= 1e-9 for value in col)}/{len(col)}" for col in zip(*deltas)]
            print(f"| {b} | {n} | " + " | ".join(passed) + " |")

        print("\n## Incremental comparisons\n")
        print("Added p50 and p95 are evaluated independently of total time. "
              "A negative gap favors Paracraft. The last column counts rounds "
              "that matched or beat Three.js on both added-time measures together.\n")
        print("| Renderer | Birds | Added p50 gap (ms) | Added p95 gap (ms) | Both in same round |")
        print("|---|---:|---:|---:|---:|")
        for b,n,deltas in differences:
            pairs = [row[2:] for row in deltas]
            joint = sum(max(pair) <= 1e-9 for pair in pairs)
            print(f"| {b} | {n} | {display([p[0] for p in pairs])} | "
                  f"{display([p[1] for p in pairs])} | {joint}/{len(pairs)} |")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", type=Path)
    summarize(parser.parse_args().path)
