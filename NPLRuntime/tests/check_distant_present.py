"""Compare D3D12 Present returns from tail_log with one NPL impostor capture.

    python check_distant_present.py trace.txt temp/impostor-ridge.csv
    python check_distant_present.py --self-test

Both inputs must come from one client run. Include a batch before and after
the capture. Output times are milliseconds from the first NPL callback.
If present, FrameStages describes the client frame containing the peak DXGI
return. Client Present ends slightly later than its underlying DXGI call.
FrameGC reports the longest atomic collection inside that client frame.
Its time is already included in the enclosing stage.
"""
import argparse
from bisect import bisect_left, bisect_right
import csv
from decimal import Decimal, InvalidOperation
from io import StringIO
from pathlib import Path
import re


BATCH = re.compile(r"D3D12Times tid=(\d+) hz=(\d+) first=(\d+) base=(\d+) dt=(\d+(?:,\d+){0,59})")
FRAME = re.compile(r"D3D12Frame tid=(\d+) serial=\d+ qpcHz=(\d+) prev=(\d+) begin=(\d+) present=(\d+) end=(\d+)\b")
STAGES = re.compile(r"FrameStages tid=(\d+) hz=(\d+) prev=(\d+) end=(\d+) gap=(\d+\.\d+) "
                    r"requestedMs=(\d+\.\d+) overflow=([01])(.*)")
STAGE = re.compile(r"(\w+)=(\d+\.\d+)/(\d+)")
GC_FRAME = re.compile(r"FrameGC tid=(\d+) hz=(\d+) prev=(\d+) end=(\d+)\b")
GC_PHASES = ("roots", "rescan", "separate", "mark", "weak")
GC_SAMPLE = re.compile(r" start=(\d+) finish=(\d+) stage=(\w+) atomicMs=(\d+\.\d+)"
                       + "".join(fr" {name}Ms=(\d+\.\d+)" for name in GC_PHASES)
                       + r" heapKB=(\d+) count=([1-9]\d*)")
ROUNDING = Decimal("0.0005")  # durations printed to the nearest microsecond


def read_present(lines):
    batches = {}
    frames, stages, collections = set(), set(), {}
    source = None
    for line_no, line in enumerate(lines, 1):
        if "FrameStages " in line:
            stages.add(line[line.index("FrameStages "):].rstrip())
        elif match := GC_FRAME.search(line):
            key = tuple(map(int, match.groups()))
            collections.setdefault(key, set()).add(line[match.end():].rstrip())
        elif match := FRAME.search(line):
            frames.add(tuple(map(int, match.groups())))
        pos = line.find("D3D12Times")
        if pos < 0:
            continue
        match = BATCH.fullmatch(line[pos:].rstrip())
        if not match:
            raise ValueError(f"trace line {line_no}: malformed or truncated D3D12Times")
        tid, hz, first, base = map(int, match.groups()[:4])
        deltas = tuple(map(int, match[5].split(",")))
        if min(tid, hz, first, *deltas) <= 0:
            raise ValueError(f"trace line {line_no}: invalid thread, frequency, sequence or interval")
        if source is not None and source != (tid, hz):
            raise ValueError(f"trace line {line_no}: mixed thread IDs or QPC frequencies")
        source = tid, hz
        batch = base, deltas
        if batches.setdefault(first, batch) != batch:
            raise ValueError(f"trace line {line_no}: conflicting duplicates at interval {first}")
    if not batches:
        raise ValueError("no D3D12Times batches in trace")

    # Join only at exact interval and counter boundaries, before conversion.
    sequence = min(batches)
    points = [batches[sequence][0]]
    for first, (base, deltas) in sorted(batches.items()):
        if first != sequence + len(points) - 1 or base != points[-1]:
            raise ValueError(f"missing, overlapping or discontinuous batch at interval {first}")
        for delta in deltas:
            points.append(points[-1] + delta)
    return sequence, points, source, frames, stages, collections


def describe_gc(samples, prev, end, hz, parts):
    if not samples:
        return ""
    if len(samples) != 1 or not (m := GC_SAMPLE.fullmatch(next(iter(samples)))):
        return "\nFrameGC unmatched (conflicting or malformed samples)"
    start, finish = int(m[1]), int(m[2])
    duration = Decimal((finish - start) * 1000) / hz
    phases = dict(zip(GC_PHASES, map(Decimal, m.groups()[4:-2])))
    if (not prev <= start <= finish <= end or abs(Decimal(m[4]) - duration) > ROUNDING
            or abs(sum(phases.values()) - duration) > len(phases) * ROUNDING):
        return "\nFrameGC unmatched (inconsistent atomic timing)"

    # Bound both edges from the exact client timestamps. The same stage
    # can recur when the application skips a render.
    left, right = Decimal((start - prev) * 1000) / hz, Decimal((end - finish) * 1000) / hz
    gap = left + duration + right
    matches = 0
    for i, (name, ms, _) in enumerate(parts):
        if name != m[3] or duration > ms + ROUNDING:
            continue
        before = sum(p[1] for p in parts[:i])
        after = sum(p[1] for p in parts[i+1:])
        earliest = max(before - i * ROUNDING, gap - ms - after - (len(parts)-i) * ROUNDING)
        latest = min(before + ms + (i+1) * ROUNDING, gap - after + (len(parts)-i-1) * ROUNDING)
        if earliest <= left and latest >= left + duration:
            matches += 1
    if matches != 1:
        return "\nFrameGC unmatched (missing or ambiguous enclosing stage)"
    peak = max(phases, key=phases.get)
    return (f"\nFrameGC included_in={m[3]} atomic_ms={duration:.3f} peak_phase={peak} "
            f"phase_ms={phases[peak]:.3f} heap_kb={m[10]} count={m[11]}")


def describe_stages(points, index, source, frames, stages, collections):
    start, end = points[index:index+2]
    hz = source[1]
    # D3D12Frame and D3D12Times share the exact DXGI return stamp. Their
    # sequence numbers differ when synchronous submissions consume serials.
    details = [f for f in frames if f[2] == start or f[5] == end]
    if details:
        tid, clock, prev, begin, present, finish = details[0]
        if (len(details) != 1 or (tid, clock) != source or (prev, finish) != (start, end)
                or not start <= begin <= present <= end):
            return "FrameStages unmatched (conflicting D3D12Frame)"

    # The client intervals are shifted forward at *both* edges. Require
    # the previous and current returns to be consecutive, even for a tie.
    matches = []
    for line in stages:
        m = STAGES.fullmatch(line)
        if not m or (int(m[1]), int(m[2])) != source:
            continue
        prev, finish = int(m[3]), int(m[4])
        if start <= prev < end <= finish and (index+2 >= len(points) or finish < points[index+2]):
            matches.append(m)
    if len(matches) != 1:
        return "FrameStages unmatched (missing or ambiguous client interval)"
    m = matches[0]
    if m[7] == "1":
        return "FrameStages overflow=1 (incomplete stages)"
    prev, finish = int(m[3]), int(m[4])
    parts = []
    for token in m[8].split():
        item = STAGE.fullmatch(token)
        if not item:
            return "FrameStages unmatched (invalid stage)"
        parts.append((item[1], Decimal(item[2]), int(item[3])))
    gap = Decimal((finish - prev) * 1000) / hz
    tail = Decimal((finish - end) * 1000) / hz
    if (not parts or parts[-1][0] != "presentCall" or abs(gap - Decimal(m[5])) > ROUNDING
            or abs(gap - sum(ms for _, ms, _ in parts)) > ROUNDING * len(parts)):
        return "FrameStages unmatched (incomplete or inconsistent stages)"
    # The final stage must contain the DXGI return and, where recorded,
    # its invocation. Stage durations are printed to the nearest microsecond.
    if (tail > parts[-1][1] + ROUNDING or
            (details and (prev > begin or Decimal((finish - present) * 1000) / hz > parts[-1][1] + ROUNDING))):
        return "FrameStages unmatched (DXGI outside presentCall)"
    wait = sum(ms for name, ms, _ in parts if name == "timer")
    timer_cycles = sum(c for name, _, c in parts if name == "timer")
    name, ms, cycles = max((p for p in parts if p[0] != "timer"), key=lambda p: p[1])
    samples = collections.get((*source, prev, finish))
    return (f"FrameStages overflow=0 timer_ms={wait:.3f} requested_ms={m[6]} timer_cycles={timer_cycles} "
            f"work={name} work_ms={ms:.3f} work_cycles={cycles} tail_ms={tail:.4f}"
            + describe_gc(samples, prev, finish, hz, parts))


def read_npl(lines):
    reader = csv.DictReader(lines, strict=True)
    fields = reader.fieldnames or []
    if not {"t", "frame_ms", "qpc_ms"}.issubset(fields) or len(set(fields)) != len(fields):
        raise ValueError("expected CSV with unique columns including t, frame_ms and qpc_ms")
    times, rows = [], []
    # Each absolute timestamp is rounded to 0.0001 ms. Check both relative
    # columns to detect missing callbacks and accidentally concatenated runs.
    tolerance = Decimal("0.0002")
    for row in reader:
        try:
            if None in row or any(not value for value in row.values()) or not re.fullmatch(r"\d+\.\d{4}", row["qpc_ms"]):
                raise ValueError
            t, frame, qpc = (Decimal(row[key]) for key in ("t", "frame_ms", "qpc_ms"))
            if not all(x.is_finite() for x in (t, frame, qpc)) or qpc < 0:
                raise ValueError
        except (ValueError, InvalidOperation):
            raise ValueError(f"CSV line {reader.line_num}: invalid or truncated row") from None
        if not times:
            if t != 0 or frame != 0:
                raise ValueError("first NPL callback must have t=frame_ms=0")
        elif (qpc <= times[-1] or frame <= 0 or abs(qpc - times[0] - t) > tolerance
              or abs(qpc - times[-1] - frame) > tolerance):
            raise ValueError(f"CSV line {reader.line_num}: inconsistent NPL timeline")
        times.append(qpc)
        rows.append(reader.line_num)
    if len(times) < 2:
        raise ValueError("at least two NPL callbacks required")
    return times, rows


def summarize(label, points, origin):
    intervals = [b - a for a, b in zip(points, points[1:])]
    n = len(intervals)
    peak = max(intervals)
    index = intervals.index(peak)
    p95 = sorted(intervals)[(95 * n - 1) // 100]  # nearest rank
    report = (f"{label} n={n} p95={p95:.4f} max={peak:.4f} >=73={sum(x >= 73 for x in intervals)} "
              f"peak_ms=[{points[index] - origin:.4f},{points[index + 1] - origin:.4f}]")
    return report, index


def compare(trace, capture):
    first, ticks, source, frames, stages, collections = read_present(trace)
    present = [Decimal(t * 1000) / source[1] for t in ticks]
    npl, rows = read_npl(capture)
    if present[0] > npl[0] or present[-1] < npl[-1]:
        raise ValueError("DXGI trace must cover both edges of the NPL capture")
    # Exclude both straddling intervals. Never clip them into shorter samples.
    lo = bisect_left(present, npl[0])
    points = present[lo:bisect_right(present, npl[-1])]
    if len(points) < 2:
        raise ValueError("no complete DXGI interval inside the NPL capture")
    callbacks, i = summarize("NPL", npl, npl[0])
    returns, j = summarize("DXGI", points, npl[0])

    def bracket(qpc):
        left, right = bisect_right(npl, qpc) - 1, bisect_left(npl, qpc)
        return str(rows[left]) if left == right else f"{rows[left]}/{rows[right]}"

    report = (f"{callbacks} csv_end_line={rows[i+1]}\n"
              f"{returns} sequence={first+lo+j} csv_start_lines={bracket(points[j])} "
              f"csv_end_lines={bracket(points[j+1])}")
    if stages:
        report += "\n" + describe_stages(ticks, lo + j, source, frames, stages, collections)
    return report


def self_test():
    a = "log: D3D12Times tid=4 hz=10000000 first=61 base=10000000 dt=100000,130000\n"
    b = "D3D12Times tid=4 hz=10000000 first=63 base=10230000 dt=730000,110000,900000\n"
    data = "t,frame_ms,qpc_ms\n0,0,1005.0000\n16,16,1021.0000\n90,74,1095.0000\n105,15,1110.0000"
    result = compare(StringIO(a + b + a + b), StringIO(data))
    assert "NPL n=3 p95=74.0000 max=74.0000 >=73=1" in result
    assert "DXGI n=3 p95=73.0000 max=73.0000 >=73=1 peak_ms=[18.0000,91.0000]" in result
    assert "sequence=63 csv_start_lines=3/4 csv_end_lines=4/5" in result
    assert "p95=1.0000" in summarize("test", list(range(20)) + [92], 0)[0]
    exact = "t,frame_ms,qpc_ms\n0,0,1023.0000\n73,73,1096.0000"
    assert "DXGI n=1 p95=73.0000" in compare(StringIO(b), StringIO(exact))
    frame = ("D3D12Frame tid=4 serial=321 qpcHz=10000000 prev=10230000 begin=10930000 "
             "present=10950000 end=10960000 gap=73.000\n")
    stage = ("FrameStages tid=4 hz=10000000 prev=10230500 end=10961500 gap=73.100 "
             "requestedMs=38.000 overflow=0 timer=36.000/4 timer=4.000/2 npl=30.000/999 "
             "scene3D=1.500/15 presentCall=1.600/30\n")
    # Neither the NPL peak nor the next app frame (whose prev is very
    # close to DXGI end) should be selected by the join.
    following = stage.replace("10230500", "10961500").replace("10961500 gap", "11692500 gap")
    for extra in (stage, frame + stage + "log: " + stage + following + frame):
        report = compare(StringIO(a + b + extra), StringIO(data))
        assert report == (result + "\nFrameStages overflow=0 timer_ms=40.000 requested_ms=38.000 timer_cycles=6 "
                          "work=npl work_ms=30.000 work_cycles=999 tail_ms=0.1500")
    gc = ("FrameGC tid=4 hz=10000000 prev=10230500 end=10961500 start=10630500 finish=10800500 "
          "stage=npl atomicMs=17.000 rootsMs=0.300 rescanMs=2.000 separateMs=12.000 markMs=2.200 "
          "weakMs=0.500 heapKB=127174 count=2\n")
    included = (report + "\nFrameGC included_in=npl atomic_ms=17.000 peak_phase=separate "
                "phase_ms=12.000 heap_kb=127174 count=2")
    for extra in ("log: " + gc + gc, gc.replace("10630500", "10630491").replace("10800500", "10800491")):
        assert compare(StringIO(a + b + extra + stage), StringIO(data)) == included
    for other in ("tid=4", "hz=10000000", "prev=10230500", "end=10961500"):
        assert compare(StringIO(a + b + stage + gc.replace(other, other+"1")), StringIO(data)) == report
    for bad in (gc + gc.replace("count=2", "count=3"), gc.partition("weakMs")[0],
                gc.replace("atomicMs=17", "atomicMs=16"), gc.replace("weakMs=0", "weakMs=1"),
                gc.replace("stage=npl", "stage=timer"), gc.replace("count=2", "count=0"),
                gc.replace("10630500", "10630489").replace("10800500", "10800489"),
                gc.replace("10630500", "10760511").replace("10800500", "10930511")):
        assert compare(StringIO(a + b + stage + bad), StringIO(data)).startswith(report + "\nFrameGC unmatched")
    assert "overflow=1" in compare(StringIO(a + b + stage.replace("overflow=0", "overflow=1")), StringIO(data))
    for extra in (following, stage.replace("tid=4", "tid=5"), stage.replace("hz=1", "hz=2"),
                  stage.replace("npl=30", "npl=29"), stage.partition("presentCall")[0],
                  stage + stage.replace("999", "998"),
                  stage.replace("1.600/30", "0.100/30").replace("1.500/15", "3.000/15"),
                  stage + frame.replace("10230000", "10230001"), stage + frame.replace("10960000", "10960001"),
                  stage + frame.replace("tid=4", "tid=8"), stage + frame.replace("10950000", "10931000")):
        assert compare(StringIO(a + b + extra), StringIO(data)).startswith(result + "\nFrameStages unmatched")
    for trace, capture in [
        (a, data), (b, data), (a + b.rstrip() + ",", data), (a + b + a.replace("130", "120"), data),
        (a + b.replace("tid=4", "tid=8"), data), (a + b.replace("63", "64"), data),
        (a + b.replace("10230000", "10230001"), data), (a + b, data.replace("90,74,1095.0000\n", "")),
        (a + b, data[:-1]), (a + b.replace("hz=100", "hz=200"), data),
    ]:
        try:
            compare(StringIO(trace), StringIO(capture))
        except ValueError:
            continue
        raise AssertionError("accepted inconsistent input")
    print("Distant Present checks passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", nargs="?", type=Path)
    parser.add_argument("capture", nargs="?", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if not args.trace or not args.capture:
        parser.error("provide a tail_log trace and one NPL CSV")
    try:
        with args.trace.open(encoding="utf-8-sig", errors="replace") as trace, \
                args.capture.open(encoding="utf-8-sig", newline="") as capture:
            print(compare(trace, capture))
    except (OSError, ValueError, csv.Error) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
