"""Compare two Haqi movement replays recorded by script/apps/Aries/Debug/MovementReplay.lua.

Frame rates differ between runs, so paths are matched by horizontal position rather than by time.
"""
import argparse
import csv
import math
import sys
from collections import defaultdict


def load(path):
    header = ""
    settle, waypoints, samples = {}, {}, defaultdict(list)
    lines = []
    with open(path, encoding="utf-8-sig") as file:
        for line in file:
            if line.startswith("#"):
                header = header or line.strip()
            else:
                lines.append(line)
    for row in csv.DictReader(lines):
        point = (float(row["x"]), float(row["y"]), float(row["z"]))
        case, index = row["case"], int(row["index"])
        if row["kind"] == "settle":
            settle[case] = point
        elif row["kind"] == "waypoint":
            waypoints[(case, index)] = (row["status"], point)
        elif row["kind"] == "sample":
            samples[case].append(point)
    return header, settle, waypoints, samples


def distance(a, b):
    return math.dist(a, b)


def path_height_gap(baseline, candidate):
    """Largest |dy| between each candidate sample and the horizontally nearest baseline sample."""
    worst = (0.0, None)
    for point in candidate:
        nearest = min(baseline, key=lambda b: (b[0] - point[0]) ** 2 + (b[2] - point[2]) ** 2, default=None)
        if nearest is None or math.hypot(nearest[0] - point[0], nearest[2] - point[2]) > 0.5:
            continue
        gap = abs(nearest[1] - point[1])
        if gap > worst[0]:
            worst = (gap, point)
    return worst


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", help="CSV from the reference engine")
    parser.add_argument("candidate", help="CSV from the engine under test")
    parser.add_argument("--tolerance", type=float, default=0.15, help="Metres allowed between matching points")
    args = parser.parse_args()

    base_header, base_settle, base_wp, base_samples = load(args.baseline)
    cand_header, cand_settle, cand_wp, cand_samples = load(args.candidate)
    print(f"baseline:  {base_header}\ncandidate: {cand_header}\n")

    failures = 0
    for case in sorted(set(base_settle) | set(cand_settle)):
        problems = []
        if case not in base_settle or case not in cand_settle:
            problems.append("missing in " + ("candidate" if case in base_settle else "baseline"))
        else:
            gap = distance(base_settle[case], cand_settle[case])
            if gap > args.tolerance:
                problems.append(f"landing after teleport differs by {gap:.2f} m "
                                f"(y {base_settle[case][1]:.2f} vs {cand_settle[case][1]:.2f})")
            indices = sorted({i for c, i in base_wp if c == case} | {i for c, i in cand_wp if c == case})
            for index in indices:
                before, after = base_wp.get((case, index)), cand_wp.get((case, index))
                if not before or not after:
                    problems.append(f"waypoint {index} missing in {'candidate' if before else 'baseline'}")
                    continue
                if before[0] != after[0]:
                    problems.append(f"waypoint {index}: {before[0]} vs {after[0]} at {after[1][0]:.2f},{after[1][1]:.2f},{after[1][2]:.2f}")
                gap = distance(before[1], after[1])
                if gap > args.tolerance:
                    problems.append(f"waypoint {index} ends {gap:.2f} m apart "
                                    f"({before[1][0]:.2f},{before[1][1]:.2f},{before[1][2]:.2f} vs "
                                    f"{after[1][0]:.2f},{after[1][1]:.2f},{after[1][2]:.2f})")
            height, where = path_height_gap(base_samples[case], cand_samples[case])
            if height > args.tolerance:
                problems.append(f"path height differs by up to {height:.2f} m near {where[0]:.2f},{where[2]:.2f}")
        print(("FAIL " if problems else "ok   ") + case)
        for problem in problems:
            print("     " + problem)
        failures += bool(problems)
    print(f"\n{failures} of {len(set(base_settle) | set(cand_settle))} cases differ")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
