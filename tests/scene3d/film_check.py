"""Check matching Film frames, geometry and lighting controls."""
import argparse
import json
import re
import statistics
from pathlib import Path

from PIL import Image, ImageChops, ImageStat


def difference(a, b):
    with Image.open(a) as image, Image.open(b) as other:
        assert image.size == other.size == (1786,782), (a,b)
        for source in (image, other):
            if max(ImageStat.Stat(source.convert("RGB")).stddev) < 10:
                raise ValueError(f"Flat capture {source.filename}")
        delta = ImageChops.difference(image.convert("RGB"), other.convert("RGB"))
        histogram = delta.histogram()
        n = delta.width * delta.height * 3
        mass = 0
        for k in range(256):
            mass += sum(histogram[k::256])
            if mass >= .99*n:
                return statistics.mean(ImageStat.Stat(delta).mean), k


def measurements(records, backends, control=None, detail=None):
    runs = sorted({key[2] for key in records})
    data = {}
    for n in (12, 100, 1000):
        data[n] = {}
        for backend in backends:
            series = []
            for run in runs:
                key = backend, n, run, 0
                empty = records[key]
                birds = records[backend, n, run, n]
                values = []
                for metric in ("p50", "p95"):
                    values.extend((empty[metric], birds[metric], birds[metric] - empty[metric]))
                if backend != "three":
                    if detail:
                        values.append(detail[backend,n,run,n]["p50"] - birds["p50"])
                    elif control:
                        values.append(control[key]["p50"] - empty["p50"])
                series.append(values)
            data[n][backend] = [f"{statistics.median(col):.2f}" for col in zip(*series)]
    return data, len(runs)


def write_viewer(folder, records, control, detail, repeat):
    """Build a local frame comparison for the complete Film suite."""
    data, rounds = measurements(records, ("three", "metal-sync", "web", "opengl", "metal"), control, detail)
    extra, repeat_rounds = measurements(repeat, ("three", "web")) if repeat else (None, 0)
    html = Path(__file__).with_name("film_compare.html").read_text()
    html = html.replace("__MEASUREMENTS__", json.dumps(data))
    html = html.replace("__BROWSER_DATA__", json.dumps(extra))
    html = html.replace("__BROWSER_ROUNDS__", str(repeat_rounds))
    html = html.replace("__HAS_DETAIL__", json.dumps(bool(detail)))
    html = html.replace("__HAS_LIGHTING__", json.dumps(bool(control)))
    html = html.replace("__ROUNDS__", str(rounds))
    html = html.replace("__FRAMES__", str(len(next(iter(records.values()))["frames"])))
    # A separate camera recording and a previous build are optional.
    html = re.sub(r'<a [^>]*data-optional href="([^"]+)">[^<]*</a>',
                  lambda m: m[0] if (folder/m[1]).is_file() else "", html)
    (folder/"index.html").write_text(html)


def check(folder, viewer=False):
    def read(name):
        result = {}
        for line in (folder/name).read_text().splitlines():
            row = json.loads(line)
            key = tuple(row[x] for x in ("backend","layout","run","count"))
            assert key not in result
            result[key] = row
        return result
    records = read("frames.jsonl")
    control = read("full-indirect.jsonl") if (folder/"full-indirect.jsonl").exists() else {}
    detail = read("full-detail.jsonl") if (folder/"full-detail.jsonl").exists() else {}
    keys = {key for key in records if key[0] != "three"}
    assert keys and (detail or control), "run --compare-lod or --compare-indirect"
    pairs = sorted({k[:2] for k in keys})
    if detail:
        assert detail.keys() == keys, "incomplete geometry control"
        print("## Geometry detail in the color and shadow passes\n")
        print("Frames use identical settings and materials. Each row gives medians across runs. "
              "Savings are the paired change in total p50 in ms. Triangle counts are sampled after timing.\n")
        print("| Backend | Birds | Full triangles | LOD triangles | Reduced instances (color / shadow) | "
              "Full p50 | LOD p50 | Saved p50 |")
        print("|---|---:|---:|---:|---:|---:|---:|---:|")
        for b,n in pairs:
            series = [(detail[k], records[k]) for k in keys if k[:2] == (b,n) and k[3] == n]
            values = []
            for fixed,auto in series:
                a,c = [row["state"]["stats"] for row in (fixed,auto)]
                assert not a["geometryLOD"] and c["geometryLOD"]
                tris = [v["triangles"] + v["shadowTriangles"] for v in (a,c)]
                assert tris[0] > tris[1] and c["reduced"] > 0 and c["shadowReduced"] > 0
                values.append([*tris, c["reduced"], c["shadowReduced"], fixed["p50"], auto["p50"],
                               fixed["p50"]-auto["p50"]])
            full,lod,col,shadow,old,new,saved = map(statistics.median, zip(*values))
            print(f"| {b} | {n} | {full:,.0f} | {lod:,.0f} | {col:,.0f} / {shadow:,.0f} | "
                  f"{old:.2f} | {new:.2f} | {saved:.2f} |")
        print()
    if control:
        keys = {key for key in records if key[0] != "three" and key[3] == 0}
        assert control.keys() == keys and keys, "incomplete lighting control"
        print("## Empty courtyard lighting cost\n")
        print("Both paths use the same build. Values are median frame times in ms. "
              "Savings use the median of paired differences, with positive values favoring the reduced path. Metal also crops unused bloom space. Both OpenGL paths keep the full bloom target.\n")
        print("| Backend | Layout | Full p50 | Reduced p50 | Saved p50 | Full p95 | Reduced p95 | Saved p95 |")
        print("|---|---:|---:|---:|---:|---:|---:|---:|")
        for b,n in pairs:
            series = [(control[k], records[k]) for k in keys if k[:2] == (b,n)]
            for full,fast in series:
                assert not full["state"]["indirect"] and fast["state"]["indirect"]
            cols = []
            for metric in ["p50", "p95"]:
                values = [(a[metric], b[metric], a[metric]-b[metric]) for a,b in series]
                cols.extend(f"{statistics.median(col):.2f}" for col in zip(*values))
            print(f"| {b} | {n} | "+" | ".join(cols)+" |")
    print("\n## Frozen image differences\n")
    print("Absolute channel error on 8-bit RGB at one second, before video encoding. "
          "Each entry gives the mean and 99th percentile. These differences include "
          "shadow placement, color, rasterization and any small pose offsets.\n")
    refs = []
    if detail:
        refs.append(("Full geometry", "detail-"))
    if control:
        refs.append(("Full indirect", "full-"))
    print("| Backend | Birds | " + "".join(name+" | " for name, _ in refs) + "Three.js |")
    print("|---|---:|" + "---:|"*(len(refs)+1))
    for b,n in pairs:
        for label in (f"empty-{n}", str(n)):
            frame = folder/f"{b}-{label}.png"
            def cell(ref):
                mean, tail = difference(frame,ref)
                return f"[{mean:.2f} / {tail}]({ref.name})"
            reference = folder/f"three-{label}.png"
            three = cell(reference) if reference.exists() else "—"
            cells = [cell(folder/(prefix+frame.name)) for _,prefix in refs]
            print(f"| [{b}]({frame.name}) | {label} | " + " | ".join(cells + [three]) + " |")
    if viewer:
        repeat = {}
        other = folder.parent/"repeat"
        if (other/"report.md").is_file() and (other/"metadata.json").is_file():
            def settings(path):
                meta = json.loads((path/"metadata.json").read_text())
                return meta["hashes"], meta["args"]["mode"], meta["args"]["frames"]
            if settings(folder) == settings(other):
                repeat = read(other.resolve()/"frames.jsonl")
        write_viewer(folder, records, control, detail, repeat)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder",type=Path)
    parser.add_argument("--viewer", action="store_true", help="Write index.html for the five-renderer suite")
    args = parser.parse_args()
    check(args.folder, args.viewer)
