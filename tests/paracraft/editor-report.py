#!/usr/bin/env python3
"""Render the assigned locale's ordered editor QA plan and recorded results."""
import argparse
import json
import os
from html import escape
from pathlib import Path
from urllib.parse import quote

BASE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("run", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--video-index", type=Path, help="Shared MP4 and stills index from editor-montage.py")
args = parser.parse_args()
locale = (args.run / "locale").read_text().strip()
if locale not in {"zh-CN", "en"}:
    parser.error(f"Unsupported locale {locale}")
zh = locale == "zh-CN"
title, procedure, expected, observed, pending = (
    ("Paracraft 编辑器 QA", "怎么测", "预期结果", "实际结果", "待执行")
    if zh else ("Paracraft editor QA", "How to test", "Expected", "Observed", "Pending")
)
labels = ({"pass": "通过", "review": "待核验", "blocked": "受阻"}
          if zh else {"pass": "Pass", "review": "Review", "blocked": "Blocked"})
review = json.loads((args.run / "editor-review.json").read_text())
movie_link = ""
if args.video_index:
    index = json.loads(args.video_index.read_text())
    media_root = args.video_index.parent
    movie_path = media_root / index["video"]
    if not movie_path.is_file():
        parser.error(f"Missing combined video {movie_path}")
    movie_url = quote(os.path.relpath(movie_path.resolve(), args.output.resolve().parent))
    movie_label = "完整测试录像" if zh else "Full test recording"
    movie_link = f'<p><a href="{movie_url}">{movie_label}</a></p>'


def timestamp(seconds):
    hours, remainder = divmod(int(seconds), 3600)
    minutes, seconds = divmod(remainder, 60)
    return f"{hours}:{minutes:02d}:{seconds:02d}" if hours else f"{minutes:02d}:{seconds:02d}"


cases = [line.split("\t") for line in (BASE / "editor-cases.tsv").read_text().splitlines()]
if len({case[0] for case in cases}) != len(cases) or set(review["cases"]) - {case[0] for case in cases}:
    parser.error("Duplicate case ID or unknown review case")
sections = []
for number, case in enumerate(cases, 1):
    case_id, *copy = case
    name, action, outcome = copy[::2] if zh else copy[1::2]
    result = review["cases"].get(case_id)
    status = labels[result["status"]] if result else pending
    note = result[locale] if result else pending
    videos = []
    for clip in result.get("clips", []) if result else []:
        if args.video_index:
            chapter = index["clips"].get(locale, {}).get(clip)
            if chapter is None:
                parser.error(f"Missing chapter for {locale}/{clip}")
            image = media_root / "images" / chapter["image"]
            if not image.is_file():
                parser.error(f"Missing evidence image {image}")
            image_url = quote(os.path.relpath(image.resolve(), args.output.resolve().parent))
            start = chapter["start"]
            end = chapter["end"]
            label = "录像" if zh else "Recording"
            videos.append(
                f'<figure><img loading="lazy" src="{image_url}" alt="{escape(name)}">'
                f'<figcaption><a href="{movie_url}#t={start:.3f}">{label} '
                f'{timestamp(start)}–{timestamp(end)}</a> · {escape(clip)}</figcaption></figure>'
            )
            continue
        path = args.run / "videos" / (clip + ".mp4")
        if not path.is_file() or not path.stat().st_size:
            parser.error(f"Missing video {path}")
        url = quote(os.path.relpath(path.resolve(), args.output.resolve().parent))
        videos.append(f'<figure><video controls preload="none" src="{url}"></video>'
                      f'<figcaption><a href="{url}">{escape(clip)}.mp4</a></figcaption></figure>')
    if result and result["status"] == "pass" and not videos and case_id != "language":
        parser.error(f"Passing editor case {case_id} requires video")
    sections.append(
        f'<section id="{escape(case_id)}"><h2>{number}. {escape(name)}</h2>'
        f'<dl><dt>{procedure}</dt><dd>{escape(action)}</dd>'
        f'<dt>{expected}</dt><dd>{escape(outcome)}</dd>'
        f'<dt>{observed} · {status}</dt><dd>{escape(note)}</dd></dl>'
        f'<div class="clips">{"".join(videos)}</div></section>'
    )
args.output.parent.mkdir(parents=True, exist_ok=True)
args.output.write_text(f'''<!doctype html>
<html lang="{locale}"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>{title}</title><style>
body{{font:16px/1.6 system-ui;color:#17293a;background:#eef4f8;margin:0}}
main{{max-width:1060px;margin:auto;padding:24px}}
header,section{{background:white;border:1px solid #d5e0ea;padding:20px;margin-bottom:14px;border-radius:10px}}
h1,h2,dl,figure{{margin:0}}dt{{font-weight:700;margin-top:.5em}}dd{{margin:0}}
.clips{{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(300px,100%),1fr));gap:16px;margin-top:12px}}
video,img{{display:block;width:100%;background:#132c47}}figcaption{{font-size:.9rem;margin-top:.4rem}}
</style><main><header><h1>{title}</h1><p>{escape(review[locale])}</p>{movie_link}</header>
{"".join(sections)}</main></html>''', encoding="utf-8")
