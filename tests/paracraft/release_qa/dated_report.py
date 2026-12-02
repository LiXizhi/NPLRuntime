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


def build_bundle(run, baseline, source, archive, cdn_root=None, auto_fixes=None, escalated_issues=None):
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

    mission = run.get("mission_summary")
    if mission:
        heading("Daily 50/50 QA allocation")
        cov = mission.get("catalog_coverage", {})
        bud = mission.get("budget", {})
        paragraph(
            f"New commits triaged: {mission.get('new_commits_total', 0)} "
            f"({len(mission.get('pool_a_mapped', []))} mapped + {len(mission.get('pool_a_dynamic', []))} dynamic diff missions, "
            f"{bud.get('pool_a_new_commits_minutes', 0)}m) · "
            f"50% Weighted-random revisit: {len(mission.get('pool_b_revisits', []))} features "
            f"({bud.get('pool_b_random_revisit_minutes', 0)}m) · "
            f"Catalog reach: {cov.get('cumulative_touched_or_planned', 0)}/{cov.get('catalog_total', 48)}"
        )
        if mission.get("pool_b_revisits"):
            paragraph("Revisited today: " + ", ".join(mission["pool_b_revisits"]))

    round_num = run.get("round")
    round_escalated = [e for e in (escalated_issues or []) if e.get("round") == round_num]
    if round_escalated:
        heading("Escalated issues requiring human review")
        table(
            ["Title", "Repo / Hold Branch", "Reason"],
            [
                (
                    e.get("title", ""),
                    f"{e.get('repo', '')} · {e.get('hold_branch', '')} ({e.get('sha', '')})",
                    "; ".join(e.get("reasons", [])),
                )
                for e in round_escalated
            ],
        )

    round_fixes = [f for f in (auto_fixes or []) if f.get("round") == round_num]
    if round_fixes:
        heading("Auto-fixed & pushed changes")
        table(
            ["Fix", "Repo / Commit", "Root Cause & Summary"],
            [
                (
                    f.get("title", ""),
                    f"{f.get('repo', '')}@{f.get('branch', '')} {f.get('commit', '')} ({f.get('status', '')})",
                    f"{f.get('root_cause', '')} — {f.get('fix_summary', '')}",
                )
                for f in round_fixes
            ],
        )

    reviewed_cua_cases = [
        c for c in run.get("cases", [])
        if (c.get("media_reviewed") or "HumanPlay" in c.get("tags", []) or "Web" in c.get("tags", []))
        and (c.get("images") or c.get("videos"))
    ]
    if reviewed_cua_cases:
        heading("Human-play (Computer Use) & Web evidence")
        for c in reviewed_cua_cases:
            html.append(f'<article><h3>{escape(c["title"])}</h3><p>{escape(c.get("summary", ""))}</p>')
            md.append(f"### {c['title']}\n\n{c.get('summary', '')}")
            for vid in c.get("videos", []):
                try:
                    rel_v = Path(vid).resolve().relative_to(source.resolve()).as_posix()
                    v_url = media_url(rel_v)
                    md.append(f"[Play recording]({v_url})")
                    html.append(f'<video controls preload="metadata" src="{escape(v_url)}"></video>')
                except ValueError:
                    pass
            if c.get("images"):
                html.append('<div class="shots">')
                for img in c["images"]:
                    try:
                        rel_i = Path(img).resolve().relative_to(source.resolve()).as_posix()
                        i_url = media_url(rel_i)
                        md.append(f"![{c['title']}]({i_url})")
                        html.append(
                            f'<figure><a href="{escape(i_url)}"><img loading="lazy" src="{escape(i_url)}" alt="{escape(c["title"])}"></a>'
                            f"<figcaption>{escape(c['id'])}</figcaption></figure>"
                        )
                    except ValueError:
                        pass
                html.append("</div>")
            html.append("</article>")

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
