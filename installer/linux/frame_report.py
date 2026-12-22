"""Summarize one or more Paracraft Linux log.txt files without uploading logs."""
import argparse
import json
import math
from pathlib import Path
import re
import statistics

FIELD = re.compile(r'(\w+)=([0-9.]+)(?:/([0-9.]+))?')
STAGES = ('loop', 'nplMain', 'npl', 'scene3D', 'blocks', 'characters', 'waterAlpha', 'gui', 'swapWait', 'swap')
PRESENT = ('slow', 'workOver30', 'waitLate4', 'swapOver8')


def frame_summary(rows):
    if not rows:
        raise ValueError('No complete LinuxFrameStats windows. Enable linuxframestats=true.')
    frames = sum(row['frames'] for row in rows)
    seconds = sum(row['frames'] / row['fps'] for row in rows)
    slow = sum(row['over40Ms'] for row in rows)
    p95 = [row['p95Ms'] for row in rows]
    return dict(windows=len(rows), frames=int(frames), meanFPS=round(frames / seconds, 2),
                minWindowFPS=min(row['fps'] for row in rows), p95MsRange=[min(p95), max(p95)],
                over40Ms=int(slow), percentOver40Ms=round(100 * slow / frames, 2))


def read_log(path, last=None):
    frames, stages, distances, presents = [], [], [], []
    with path.open(encoding='utf-8', errors='replace') as log:
        for line in log:
            if line.startswith('LinuxFrameStats '):
                values = {k: float(v) for k, v, _ in FIELD.findall(line)}
                if (not all(math.isfinite(values.get(k, math.nan)) for k in
                            ('frames', 'fps', 'p95Ms', 'over40Ms')) or values['fps'] <= 0
                        or values['frames'] <= 0 or not 0 <= values['over40Ms'] <= values['frames']):
                    raise ValueError(f'Invalid frame window in {path.name}')
                frames.append(values)
            elif line.startswith('LinuxFrameStages mean/peakMs'):
                stages.append({k: (float(v), float(p)) for k, v, p in FIELD.findall(line)
                               if p and k in STAGES})
            elif line.startswith('LinuxPresent '):
                counts = {k: int(v) for k, v, _ in FIELD.findall(line)
                          if k in PRESENT and v.isdecimal()}
                if all(k in counts and counts[k] <= counts['slow'] <= 120 for k in PRESENT):
                    presents.append(counts)
            elif 'actual render dist is set to' in line:
                match = re.search(r'actual render dist is set to (\d+)', line)
                if match:
                    distances.append(int(match[1]))
    if last is not None:
        if len(frames) < last:
            raise ValueError(f'{path.name} contains only {len(frames)} complete frame windows')
        frames, stages, presents = frames[-last:], stages[-last:], presents[-last:]
    result = dict(file=path.name, **frame_summary(frames), loggedDistances=distances)
    if presents:
        # Causes overlap within the same slow swap. These 120-swap windows
        # are independent of the engine's focused frame counter.
        result['presentation'] = dict(windows=len(presents),
                                      **{k: sum(row[k] for row in presents) for k in PRESENT})
    if stages:
        # Trace boundaries and the focused interval counters are independent.
        # Never add nested times or infer a global percentile from window P95s.
        result['stageMs'] = {}
        for key in STAGES:
            samples = [row[key] for row in stages if key in row]
            if samples:
                means, peaks = zip(*samples)
                result['stageMs'][key] = dict(windows=len(samples),
                                              medianMean=round(statistics.median(means), 2),
                                              medianPeak=round(statistics.median(peaks), 2),
                                              peak=max(peaks))
    return result, frames


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('logs', type=Path, nargs='+', help='one engine log per run')
    cli.add_argument('--last', type=int, help='use the last N complete windows in each log')
    args = cli.parse_args()
    if args.last is not None and args.last <= 0:
        cli.error('--last must be positive')
    try:
        reports, frames = zip(*(read_log(path, args.last) for path in args.logs))
        print(json.dumps(dict(runs=reports, combined=frame_summary([w for run in frames for w in run])),
                         indent=2))
    except (ValueError, OSError) as err:
        cli.error(str(err))


if __name__ == '__main__':
    main()
