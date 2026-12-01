"""Build a portable report for one recorded QA round, offline or for a CDN."""

from datetime import datetime
from hashlib import sha256
from html import escape
from pathlib import Path
import json
import shutil
from tempfile import NamedTemporaryFile
from urllib.parse import urlsplit


def write_text(path, text):
    with NamedTemporaryFile(
        dir=path.parent, delete=False, mode="w", encoding="utf-8"
    ) as tmp:
        tmp.write(text)
    Path(tmp.name).replace(path)


def build_bundle(run, baseline, source, archive, cdn_root=None):
    date = datetime.fromisoformat(run["timestamp"]).strftime("%Y%m%d")
    key = f"{date}/round-{run['round']:03d}"
    folder = archive / key
    assets = folder / "assets"
    assets.mkdir(parents=True, exist_ok=True)
    prefix = ""
    if cdn_root:
        url = urlsplit(cdn_root)
        if (
            url.scheme != "https"
            or not url.hostname
            or url.username
            or url.password
            or url.query
            or url.fragment
        ):
            raise ValueError(
                "Supply an HTTPS CDN root without credentials, query or fragment"
            )
        prefix = f"{cdn_root.rstrip('/')}/{key}/"

    referenced_assets = set()

    def media_url(filename):
        path = (source / filename).resolve()
        if not path.is_relative_to(source.resolve()):
            raise ValueError(f"Media is outside the report directory: {filename}")
        with path.open("rb") as stream:
            digest = sha256()
            for chunk in iter(lambda: stream.read(1048576), b""):
                digest.update(chunk)
        name = digest.hexdigest() + path.suffix.lower()
        target = assets / name
        if not target.exists():
            with (
                NamedTemporaryFile(dir=assets, delete=False) as tmp,
                path.open("rb") as stream,
            ):
                shutil.copyfileobj(stream, tmp)
            Path(tmp.name).replace(target)
        referenced_assets.add("assets/" + name)
        return prefix + "assets/" + name

    title = (
        f"Paracraft / NPLRuntime QA · {run['timestamp'][:10]} · Round {run['round']}"
    )
    md = [f"# {title}"]
    html = [f"<h1>{escape(title)}</h1>"]

    def heading(label):
        md.append("## " + label)
        html.append(f"<h2>{escape(label)}</h2>")

    def paragraph(value):
        md.append(value)
        html.append(f"<p>{escape(value)}</p>")

    def table(headers, rows):
        md.append("| " + " | ".join(headers) + " |\n|" + "---|" * len(headers))
        html.append("<table><tr>" + "".join(f"<th>{h}</th>" for h in headers) + "</tr>")
        lines = []
        for row in rows:
            lines.append(
                "| "
                + " | ".join(str(v).replace("|", r"\|").replace("\n", " ") for v in row)
                + " |"
            )
            html.append(
                "<tr>" + "".join(f"<td>{escape(str(v))}</td>" for v in row) + "</tr>"
            )
        md[-1] += "\n" + "\n".join(lines)
        html.append("</table>")

    summary = run["summary"]
    paragraph(
        f"{run['verdict']} · {summary['pass']}/{summary['total']} suites passed · "
        f"{summary.get('assertions_passed', 0)} passed assertions · {summary.get('assertions_failed', 0)} failed assertions"
    )
    paragraph(
        " · ".join(
            str(v)
            for v in (
                run["timestamp"],
                run.get("os"),
                run.get("renderer"),
                run.get("diversity", {}).get("seed"),
            )
            if v
        )
    )
    paragraph(" · ".join(f"{k} {v}" for k, v in run.get("revisions", {}).items()))
    for finding in run.get("findings", []):
        paragraph(finding)

    heading("Visual baseline")
    workflows = baseline.get("workflows", [])
    count = sum(len(w["images"]) for w in workflows)
    paragraph(f"{len(workflows)} workflow recordings · {count} reviewed screenshots")
    if len(workflows) < 10 or not 30 <= count <= 50:
        paragraph(
            "Visual baseline requires review. Target: 10 or more workflow recordings and 30–50 distinct screenshots."
        )
    for field in ("environment", "scope", "findings", "method"):
        if baseline.get(field):
            paragraph(baseline[field])
    for workflow in workflows:
        label = workflow["title"]
        url = media_url(workflow["video"])
        md.append(f"### {label}\n\n[Play recording]({url})")
        html.append(
            f'<article><h3>{escape(label)}</h3><video controls preload="metadata" src="{escape(url)}"></video><div class="shots">'
        )
        for shot in workflow["images"]:
            label = shot["label"]
            url = media_url(shot["file"])
            md.append(f"![{label}]({url})")
            html.append(
                f'<figure><a href="{escape(url)}"><img loading="lazy" src="{escape(url)}" alt="{escape(label)}"></a>'
                f"<figcaption>{escape(label)}</figcaption></figure>"
            )
        html.append("</div></article>")

    for label, cases in (
        ("Automated suites", run.get("cases", [])),
        ("Supplemental checks", run.get("supplemental_cases", [])),
    ):
        if cases:
            heading(label)
            table(
                ["Case", "Status", "Observation"],
                [(c["title"], c["status"], c["summary"]) for c in cases],
            )
    heading("Release gates")
    table(
        ["Area", "Status", "Coverage and open checks"],
        [(g["name"], g["status"], g["note"]) for g in run.get("release_gates", [])],
    )
    stem = "paracraft_nplruntime_qa_" + date
    write_text(folder / (stem + ".md"), "\n\n".join(md) + "\n")
    style = """body{font:16px/1.55 system-ui,sans-serif;max-width:980px;margin:auto;padding:24px;color:#192638}
h2{margin-top:2em}article{padding:1em;background:#eff4f8;margin:1em 0}video{width:min(100%,680px)}
.shots{display:flex;flex-wrap:wrap;gap:12px}figure{margin:.5em 0;flex:1 1 180px}img{width:100%}
table{width:100%;border-collapse:collapse}th,td{text-align:left;vertical-align:top;border-bottom:1px solid #bbc8d5;padding:8px}
p,td{overflow-wrap:anywhere}"""
    report = folder / (stem + ".html")
    write_text(
        report,
        '<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">'
        f"<title>{escape(title)}</title><style>{style}</style><main>"
        + "\n".join(html)
        + "</main></html>\n",
    )
    write_text(
        folder / "assets.json", json.dumps(sorted(referenced_assets), indent=2) + "\n"
    )
    return report
