"""Keep worker and batch receipts bound to their plan, run, scope and inputs."""

import re
import tomllib

from tools.evidence.common import sha256_value
from tools.evidence.identity import canonical_digest as digest


# Offline commands and hosted receipts must agree on the complete partition.
TOOL_DOMAINS = {
    "tools": ("ci", "configure", "testing"),
    "integration": ("integration", "freertos"),
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def hosted_reports(root, event="schedule", impact=None):
    """Resolve the input closure for each hosted board. Unknowns expand it."""
    from scripts.ci.esp_hosted import CHIPS
    reports, owners, targets = [], {}, set()
    for assembly in sorted((root / "boards/espressif").glob("*/*.toml")):
        spec = tomllib.loads(assembly.read_text(encoding="utf8"))
        target = spec["target"]
        require(re.fullmatch(r"esp32[a-z0-9]*", target) and assembly.parent.name == target
                and re.fullmatch(r"[a-z][a-z0-9_-]*", assembly.stem),
                "invalid hosted hardware identity")
        report = f"esp-hosted/{target}/{assembly.stem}/report.json"
        reports.append(report)
        targets.add(target)
        for member in (assembly, assembly.parent / "board.json",
                       root / "soc/espressif/facts" / (target + ".json")):
            require(member.is_file(), "incomplete hosted assembly")
            owners.setdefault(member.relative_to(root).as_posix(), set()).add(report)
    require(targets == CHIPS.keys(), "incomplete hosted matrix")
    if (event not in ("push", "pull_request") or not impact or not impact["changes"]
            or impact.get("history_verified") is not True):
        return reports
    if impact["mode"] in ("behavior-test", "prose"):
        return []
    affected = set()
    for row in impact["changes"]:
        if row["path"] not in owners:
            return reports
        affected.update(owners[row["path"]])
    return [name for name in reports if name in affected]


def result(row, source, plan_sha, artifact_id, artifact_sha, reports):
    require(isinstance(artifact_id, str) and re.fullmatch("[1-9][0-9]*", artifact_id),
            "invalid artifact ID")
    require(isinstance(reports, dict) and reports and set(reports) == set(row["reports"]),
            "incomplete report set for " + row["id"])
    # The plan digest binds the selection reason. Workers only see the static obligation.
    contract = {key: value for key, value in row.items() if key != "reason"}
    return dict(schema=1, kind="verification-result", id=row["id"], contract=digest(contract),
                plan=sha256_value(plan_sha), checkout=source[row["revision"]],
                run_id=source["run_id"], attempt=source["attempt"], status="passed",
                artifact_id=artifact_id, artifact_sha256=sha256_value(artifact_sha),
                reports={key: sha256_value(value) for key, value in reports.items()})


def aggregate(expected, receipts):
    required = {row["id"]: row for row in expected["obligations"]}
    require(required and len(required) == len(expected["obligations"]), "invalid obligation set")
    plan_sha = digest(expected)
    seen, artifacts = set(), set()
    for receipt in receipts:
        name = receipt.get("id") if isinstance(receipt, dict) else None
        require(isinstance(name, str) and name in required and name not in seen,
                f"unexpected or duplicate verification result {name!r}")
        seen.add(name)
        number = receipt.get("artifact_id")
        wanted = result(required[name], expected["source"], plan_sha, number,
                        receipt.get("artifact_sha256"), receipt.get("reports"))
        require(digest(receipt) == digest(wanted), "incorrect result for " + name)
        require(number not in artifacts, "artifact reused across obligations")
        artifacts.add(number)
    require(seen == required.keys(), "missing results " + str(sorted(required.keys() - seen)))
    return dict(schema=1, kind="verification-summary", plan=plan_sha, source=expected["source"],
                status="passed", results=sorted(receipts, key=lambda r: r["id"]),
                not_applicable=expected["not_applicable"])


def check_chunk(row, report, source):
    expected = [dict(name=case["name"], status="PASS", exits=[0] * len(case["commands"]))
                for case in row["cases"]]
    actual = dict(chunk=row["id"], digest=row["assembly"], source=source["checkout"],
                  run_id=source["run_id"], attempt=source["attempt"],
                  plan=row["cases"], results=expected)
    require(digest(report) == digest(actual), "assembly receipt drift in " + row["id"])
