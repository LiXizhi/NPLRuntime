#!/usr/bin/env python3
"""Build one MP4 and a timestamp index for one reviewed editor run."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

base = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("output", type=Path, help="Language directory for the MP4, images and index")
parser.add_argument("run", type=Path, help="One reviewed run directory")
args = parser.parse_args()
output = args.output.resolve()
cases = [line.split("\t", 1)[0] for line in (base / "editor-cases.tsv").read_text().splitlines()]
locale = (args.run / "locale").read_text().strip()
if locale not in {"zh-CN", "en"}:
    parser.error(f"Unsupported locale {locale}")
results = json.loads((args.run / "editor-review.json").read_text())["cases"]
names = list(dict.fromkeys(clip for case in cases for clip in results.get(case, {}).get("clips", [])))
clips = [(args.run / "videos" / (name + ".mp4")).resolve() for name in names]
if not clips:
    parser.error("No reviewed clips")
output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=output) as staging:
    staging = Path(staging)
    images = staging / "images"
    images.mkdir()
    binary = staging / "montage"
    movie = staging / f"paracraft-qa-{locale}.mp4"
    subprocess.run(["swiftc", "-parse-as-library", str(base / "editor-montage.swift"), "-o", str(binary)], check=True)
    chapters = json.loads(subprocess.check_output([binary, movie, images, *clips]))
    if len(chapters) != len(names):
        raise RuntimeError("Expected one timestamp entry per clip")
    index = {locale: dict(zip(names, chapters))}
    final_images = output / "images"
    final_images.mkdir(exist_ok=True)
    for image in images.iterdir():
        image.replace(final_images / image.name)
    movie.replace(output / movie.name)
    (output / "video-index.json").write_text(
        json.dumps({"video": movie.name, "duration": chapters[-1]["end"], "clips": index}, indent=2) + "\n"
    )
