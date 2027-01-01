"""Token count for the two editable demos, excluding the timing harness."""
import argparse
import json
from pathlib import Path

import tiktoken

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("--scripts", type=Path, default=here.parents[2]/"ParaEngine/paraworld")
args = parser.parse_args()
codec = tiktoken.get_encoding("o200k_base")


def split(text, names, comment):
    sections = {name: [] for name in names.values()}
    section = "setup"
    for line in text.splitlines():
        for marker, name in names.items():
            if line.startswith(marker):
                section = name
        code = line.split(comment)[0].rstrip()
        if code:
            sections[section].append(code + "\n")
    counts = {k: dict(lines=len(v), tokens=len(codec.encode("".join(v)))) for k, v in sections.items()}
    counts["total"] = {k: sum(row[k] for row in counts.values()) for k in ["lines", "tokens"]}
    return counts


npl = (args.scripts/"script/test/Scene3DCourtyard.lua").read_text().split("]]",1)[1]
js = (here/"courtyard.js").read_text()
left = split(npl, {"local function pigeon": "bird", "local function courtyard": "environment",
                   "function Courtyard.build": "game", "function Courtyard.start": "setup"}, "--")
right = split(js, {"import ": "setup", "function pigeon": "bird", "function courtyard": "environment",
                   "export function createGame": "game"}, "//")
print(json.dumps(dict(tiktoken=tiktoken.__version__, encoding=codec.name, npl=left, three=right,
                      ratio=left["total"]["tokens"]/right["total"]["tokens"]), indent=2))
