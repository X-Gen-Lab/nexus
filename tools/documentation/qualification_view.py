"""Publish portable references for one immutable, independently reviewed SDK run."""
from __future__ import annotations

import argparse
from collections import defaultdict
from fnmatch import fnmatchcase
import hashlib
from html import escape
import json
from pathlib import Path, PureWindowsPath
import re
import shlex
import tarfile
import tempfile

from tools.configure import authored, packages
from tools.documentation import build
from tools.evidence.common import digest, file_identity, load_json, parse_json, sha256_value
from tools.evidence.identity import canonical_digest, observe_git_source
from tools.maintenance import capabilities, consumer_profiles as profiles


def require(condition, message):
    if not condition:
        raise ValueError(message)


def bound_sdk(source, verification, expected, manifest, archive):
    """Treat host paths as historical labels, never as locations to re-open."""
    observed = verification.read_bytes()
    require(hashlib.sha256(observed).hexdigest() == sha256_value(expected), "unreviewed verification bytes")
    report = parse_json(observed)
    raw = manifest.read_bytes()
    sdk = parse_json(raw)
    require(len(raw) == report["manifest"]["size"] and
            hashlib.sha256(raw).hexdigest() == report["manifest"]["sha256"], "manifest identity")
    files = sdk["files_sha256"]
    require(sdk["kind"] == "nexus-installed-source-sdk" and sdk["schema"] == 3
            and sdk["publishable"] is True and sdk["source_dirty"] is False
            and files and canonical_digest(files) == sdk["snapshot_sha256"], "invalid SDK snapshot")
    for record in (report, sdk):
        require(not source["dirty"] and source["commit"] == record["source_revision"]
                and source["tree"] == record["source_tree"], "stale or dirty source")
    profiles.require_full_consumers(report, sdk)
    package = report["archive"]
    leaf = PureWindowsPath(package["path"]).name
    path = archive or verification.with_name(leaf)
    actual = file_identity(path)
    require(actual["sha256"] == package["sha256"] and actual["size"] == package["size"],
            "SDK archive identity")
    with tarfile.open(path, "r|gz") as stream:
        matches = 0
        for member in stream:
            if member.name.endswith("/share/nexus/src/.nexus-source-sdk.json"):
                require(member.isfile() and member.size == len(raw)
                        and stream.extractfile(member).read() == raw, "embedded manifest mismatch")
                matches += 1
        require(matches == 1, "missing or duplicate embedded SDK manifest")
    return report, sdk


def fixture_consumers(rows, consumers):
    """Cross-reference identical assembly paths without inferring mode execution."""
    by_path = defaultdict(list)
    for consumer in consumers:
        if consumer["assembly"]:
            by_path[consumer["assembly"]].append(consumer["name"])
    return [dict(row, sdk_consumers=sorted({name for path in row["fixtures"] for name in by_path[path]}))
            for row in rows]


def references(root, sdk, consumers):
    for consumer in consumers:
        if consumer["assembly"]:
            require(digest(root / consumer["assembly"]) == consumer["assembly_sha256"],
                    "stale assembly " + consumer["name"])
    schemas = {}
    for kind, generate in (("assembly", authored.editor_schema), ("soc-package", packages.manifest_schema)):
        key = f"tools/configure/{kind}.schema.json"
        schema = generate()
        require(schema == load_json(root / key) and digest(root / key) == sdk["files_sha256"][key],
                "stale schema " + kind)
        schemas[kind] = schema
    # The Doxygen build remains the API authority. Index its public inputs only.
    doxyfile = (root / "Doxyfile").read_text(encoding="utf-8")
    exclude = shlex.split(re.search(r"^EXCLUDE_PATTERNS\s*=\s*(.*)$", doxyfile, re.MULTILINE)[1])
    headers = {}
    for folder in build._api_roots(root):
        require(folder.is_dir(), "missing API source root")
        for path in folder.rglob("*.h"):
            name = path.relative_to(root).as_posix()
            if not any(fnmatchcase(name, pattern) for pattern in exclude):
                headers[name] = digest(path)
    require(headers, "empty Doxygen header index")
    rows = capabilities.collect(root)
    require(rows, "empty capability registry")
    capabilities.check_block((root / capabilities.DOCUMENT).read_text(encoding="utf-8"),
                             capabilities.render(rows))
    return {"schemas": schemas, "public_headers": headers, "declarations": fixture_consumers(rows, consumers)}


# Human labels live beside the machine keys. No localized copy of the evidence.
LABELS = {
    "title": ("平台声明与 SDK 验证", "Platform declarations and SDK verification"),
    "source": ("源码提交", "Source revision"),
    "tree": ("源码树", "Source tree"),
    "scope": ("本次接受的 SDK 软件证据", "Accepted SDK software evidence"),
    "native_executed": ("Native 已执行", "Native executed"),
    "arm_linked": ("ARM 已编译链接", "ARM compiled and linked"),
    "not_executed": ("未执行", "Not executed"),
    "limits": ("ARM 设备运行、物理 HIL、时序及电气验证",
               "ARM device execution, physical HIL, timing and electrical validation"),
    "commands": ("命令数", "Commands"),
    "consumer": ("消费者", "Consumer"),
    "result": ("软件观察范围", "Software observation"),
    "declared": ("平台能力声明", "Declared platform capabilities"),
    "boundary": ("仅列出使用相同装配的消费者，不能据此推断该模式已执行或通过实板验收。",
                 "Shared assemblies do not establish mode execution or board qualification."),
    "details": ("路线、板卡、夹具和源码", "Routes, boards, fixtures and sources"),
    "routes": ("已审路线", "Reviewed routes"),
    "boards": ("参考板卡", "Reference boards"),
    "fixtures": ("解析器夹具", "Resolver fixtures"),
    "exports": ("所选源码", "Selected sources"),
    "sdk_consumers": ("同一装配的 SDK 消费者", "SDK consumers of the same assembly"),
    "schemas": ("配置字段", "Configuration fields"),
    "required": ("必填", "Required"),
    "constraint": ("完整约束见 JSON 中的 schema，条件字段须经配置器检查。",
                   "See the JSON schema for full constraints. The configurator checks conditional fields."),
    "api": ("Doxygen 公共头输入", "Doxygen public headers"),
    "hashes": ("证据摘要", "Evidence digests"),
}

STYLE = """
*{box-sizing:border-box}body{margin:0;background:#f5f7fa;color:#192d43;font:1rem/1.65 system-ui,sans-serif}
main{max-width:72rem;margin:auto;padding:1.25rem}header{background:#113452;color:white;padding:1.6rem}
a{color:#075d64}header a{color:#abf0e7}nav{display:flex;flex-wrap:wrap;gap:.4rem 1.4rem}
h1,h2{letter-spacing:-.02em;line-height:1.3}h2{margin:0 0 .75rem}
section{background:white;border:1px solid #dbe2eb;padding:1.2rem;margin-block:1rem}
table{border-collapse:collapse;width:100%;table-layout:fixed}th,td{text-align:left;padding:.5rem}
tr{border-bottom:1px solid #dbe2eb}code,td,dd,summary{overflow-wrap:anywhere}
summary{cursor:pointer;padding:.3rem 0}details[open]>summary{color:#005861}
pre{white-space:pre-wrap;overflow-wrap:anywhere;background:#f5f7fa;padding:.8rem}
aside{padding:.7rem 1rem;border-left:.3rem solid #af490a;background:#fff3df}
@media(max-width:40rem){main,section,header{padding:.8rem}td,th{padding:.25rem}h1{font-size:1.5rem}}
"""


def render(data, language):
    """One portable, script-free page per language, both reading the same rows."""
    english = language == "en"
    label = {key: value[int(english)] for key, value in data["labels"].items()}
    other = '<a href="index.html">简体中文</a>' if english else '<a href="en.html">English</a>'
    sections = ("scope", "declared", "schemas", "api", "hashes")
    nav = "".join(f'<a href="#{k}">{label[k]}</a>' for k in sections)
    rows = data["consumers"]
    summary = " · ".join(f'{label[key]} {sum(r["scope"] == key for r in rows)}'
                         for key in ("native_executed", "arm_linked"))
    lines = [
        '<!doctype html><html lang="' + ("en" if english else "zh-CN") + '"><meta charset="utf-8">',
        '<meta name="viewport" content="width=device-width,initial-scale=1">',
        f'<title>{label["title"]}</title><style>{STYLE}</style><body><main>',
        f'<header><nav>{other}<a href="qualification.json">JSON</a></nav><h1>{label["title"]}</h1>',
        f'{label["source"]} <code>{data["source"]["commit"]}</code><br>',
        f'{label["tree"]} <code>{data["source"]["tree"]}</code><nav>{nav}</nav></header>',
        f'<section id="scope"><h2>{label["scope"]} · {len(rows)}</h2>',
        f'<p>{summary}</p>',
        f'<aside><strong>{label["not_executed"]}</strong> · {label["limits"]}</aside>',
        '<table><thead><tr>' + "".join(f'<th>{label[key]}</th>' for key in
                                        ("consumer", "result", "commands")) + '</tr></thead><tbody>',
    ]
    for row in rows:
        source = f'<br><small><code>{escape(row["assembly"])}</code></small>' if row["assembly"] else ""
        lines.append(f'<tr><td>{escape(row["name"])}{source}</td><td>{label[row["scope"]]}</td>'
                     f'<td>{row["commands"]}</td></tr>')
    lines.append('</tbody></table></section>')
    lines.append(f'<section id="declared"><h2>{label["declared"]} · {len(data["declarations"])}</h2>'
                 f'<p>{label["boundary"]}</p><p>{label["details"]}</p>')
    for row in data["declarations"]:
        title = " / ".join(escape(row[k]) for k in ("family", "controller", "kind", "mode"))
        lines.append(f'<details><summary>{title}</summary><dl>')
        for key in ("routes", "boards", "fixtures", "exports", "sdk_consumers"):
            entries = "<br>".join(map(escape, row.get(key, []))) or "—"
            lines.append(f'<dt>{label[key]}</dt><dd><code>{entries}</code></dd>')
        lines.append("</dl></details>")
    lines.append(f'</section><section id="schemas"><h2>{label["schemas"]}</h2><p>{label["constraint"]}</p>')
    for key, schema in data["schemas"].items():
        lines.append(f'<h3>{escape(key)}</h3>')
        for field, rules in sorted(schema["properties"].items()):
            badge = " · " + label["required"] if field in schema["required"] else ""
            text = escape(json.dumps(rules, ensure_ascii=False, indent=2, sort_keys=True))
            lines.append(f'<details><summary>{escape(field)}{badge}</summary><pre>{text}</pre></details>')
    lines.append("</section>")
    for key, field in (("api", "public_headers"), ("hashes", "evidence_sha256")):
        lines.append(f'<section id="{key}"><h2>{label[key]} · {len(data[field])}</h2>')
        for path, sha in sorted(data[field].items()):
            lines.append(f'<details><summary>{escape(path)}</summary><code>{escape(sha)}</code></details>')
        lines.append("</section>")
    return "\n".join(lines + ["</main></body></html>", ""])


def generate(root, verification, expected, manifest, archive, output):
    """Run from the repository with python -m tools.documentation.qualification_view."""
    root = root.resolve()
    require(not output.exists() and not output.is_symlink(), "choose a fresh view directory")
    source = observe_git_source(root)
    report, sdk = bound_sdk(source, verification, expected, manifest, archive)
    consumers = profiles.consumer_rows(report, sdk)
    data = {
        "schema_version": 1, "kind": "sdk_reference_view", "qualification": False,
        "source": {k: source[k] for k in ("commit", "tree")}, "labels": LABELS,
        "consumers": consumers, "not_executed": ["arm_runtime", "physical_hil", "timing", "electrical"],
        "evidence_sha256": {"verification": expected, "manifest": report["manifest"]["sha256"],
                            "archive": report["archive"]["sha256"], "snapshot": sdk["snapshot_sha256"]},
        **references(root, sdk, consumers),
    }
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        folder = Path(temp) / "view"
        folder.mkdir()
        for lang, page in (("zh_CN", "index.html"), ("en", "en.html")):
            (folder / page).write_text(render(data, lang), encoding="utf-8", newline="\n")
        (folder / "qualification.json").write_text(
            json.dumps(data, ensure_ascii=False, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
        require(observe_git_source(root) == source, "source changed during projection")
        bound_sdk(source, verification, expected, manifest, archive)
        folder.rename(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=Path.cwd(), help="clean source at the tested revision")
    parser.add_argument("--verification", type=Path, required=True)
    parser.add_argument("--verification-sha256", required=True, help="trusted digest from upstream review")
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--archive", type=Path, help="SDK tar.gz, defaults to the report directory")
    parser.add_argument("--output", type=Path, required=True, help="new output directory outside tracked sources")
    args = parser.parse_args()
    try:
        generate(args.source, args.verification, args.verification_sha256,
                 args.manifest, args.archive, args.output)
    except (KeyError, TypeError, ValueError, OSError, tarfile.TarError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
