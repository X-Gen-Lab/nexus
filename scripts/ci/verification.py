"""Build a verification plan and join worker receipts for one checkout and attempt."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
if __package__ in (None, ""):
    sys.path.insert(0, str(ROOT))

from scripts.ci import assembly_chunks, verification_reports as validate
from scripts.ci.check_required_jobs import required_jobs
from tools.evidence.common import atomic_json, digest as file_digest, load_json, sha256_value
from tools.evidence.identity import canonical_digest as digest

# Runner seconds from CI 49039255013. Missing estimates leave the worker required.
WORKER_SECONDS = {
    "style": 145, "docs": 225, "tools": 1139, "sdk": 1479, "tidy": 1205, "cppcheck": 1587,
    "native-debug": 353, "native-release": 295, "native-asan": 363, "native-tsan": 364,
    "arch": 338, "threadx": 184, "os-security": 272,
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


def obligations(root):
    """Derive assembly cases from the same declarations as the workers."""
    rows = []

    def add(name, job, reports, **extra):
        rows.append(dict(id=name, job=job, reports=reports,
                         revision="head" if name in ("sdk", "style") else "checkout",
                         prerequisites=["changes"], **extra))

    add("style", "code-quality", ["quality/style-gate.json"])
    add("docs", "docs", ["documentation/documentation-build.json", "quality/docs-tests.json"])
    add("tools", "tool-contracts", [
        f"quality/tools-{suite}.json"
        for suite in ("ci", "configure", "testing", "integration", "freertos")])
    add("sdk", "tool-contracts", ["quality/sdk-consumers/verification.json",
                                  "quality/robot/evidence/verification.json"])
    for name in ("tidy", "cppcheck"):
        tool = "clang-tidy" if name == "tidy" else name
        add(name, "code-quality", [f"quality/{tool}.schedule.json"])
    for name in ("native-debug", "native-release", "native-asan", "native-tsan"):
        add(name, "build-test", [f"{name}/tdd/execution.json", f"{name}/tdd/build-schedule.json"])
    add("arch", "build-test", [name + "/report.json" for name in (
        "arch-compiler", "cache-control", "cortex-runtime", "os-profiles",
        "os-wait-cost", "os-resources", "stm32-memory")] + ["stm32f4-devices/results.json"])
    add("esp-hosted", "build-test", hosted_reports(root))
    add("threadx", "build-test", ["os-threadx/report.json"])
    add("os-security", "build-test", ["os-mpu/mpu-matrix.json",
                                      "os-secure-runtime/secure-matrix.json"])
    for chunk in assembly_chunks.contracts(assembly_chunks.plan(root)):
        add(chunk["id"], "build-test", ["assembly-results/report.json",
                                       "assembly-results/observed.json"],
            cases=chunk["cases"], assembly=chunk["assembly"])
    for row in rows:
        row["estimated_seconds"] = (sum(assembly_chunks.provider_seconds(case["name"])
                                        for case in row.get("cases", ()) if not case["preset"])
                                    or WORKER_SECONDS.get(row["id"]))
    return rows


def plan(source, scope, impact, root=ROOT):
    flags = {name: str(value).lower() for name, value in scope.items()}
    required = required_jobs(flags, source["event"])
    selected, excluded = [], {}
    for row in obligations(root):
        job = row["job"]
        active = required["build-test"] if row["id"] in ("tidy", "cppcheck") else required[job]
        if row["id"] == "esp-hosted" and active:
            row["reports"] = hosted_reports(root, source["event"], impact)
            active = bool(row["reports"])
        if active:
            row["reason"] = ("required for every change" if row["id"] == "style" else
                             f"{job} required by {impact['mode']}")
            selected.append(row)
        else:
            excluded[row["id"]] = f"{impact['mode']} has no applicable {row['id']} inputs"
    return dict(schema=1, kind="verification-plan", source=source, scope=scope,
                impact=impact, obligations=selected, not_applicable=excluded)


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


def read_reports(build, row, source):
    reports = {}
    name = row["id"]
    native_schedule = package = None
    for relative in row["reports"]:
        path = build / relative
        report = load_json(path, max_bytes=64 << 20)
        if relative == "assembly-results/observed.json":
            archive = build / "assembly-evidence.tgz"
            bundle = report.get("archive", {})
            require(report.get("schema") == 1 and report.get("source") == source["checkout"]
                    and report.get("chunk") == name and report.get("assembly") == row["assembly"]
                    and isinstance(report.get("images"), dict) and bundle.get("count", 0) > 0
                    and archive.is_file() and bundle.get("bytes") == archive.stat().st_size
                    and bundle.get("sha256") == file_digest(archive), "wrong archive for " + name)
        elif "cases" in row:
            check_chunk(row, report, source)
        elif relative.endswith("/execution.json"):
            native_schedule = validate.check_native(path.parent, name, report)
        else:
            require(report.get("status") == "passed", "unsuccessful report " + relative)
            if relative.endswith(("schedule.json", "build-schedule.json")):
                from scripts.ci.scheduling import validate_schedule
                validate_schedule(report)
                if name.startswith("native-"):
                    require(report["plan_sha256"] == native_schedule, "build/test schedule mismatch")
                require(report.get("preset" if name.startswith("native-") else "kind") == name,
                        "wrong schedule identity")
            elif name == "esp-hosted":
                validate.check_hosted(ROOT, source, path, report)
            elif name == "style":
                require(report.get("full_source_check") is True and report.get("source_files_checked"),
                        "incomplete style coverage")
            elif name == "tools" or relative.endswith("docs-tests.json"):
                validate.check_suite(relative, report)
            elif name == "sdk" and "robot/" in relative:
                wheel, = (build / "wheels").glob("*.whl")
                validate.check_robot(path.parent, source, report, package, wheel)
            elif name == "sdk":
                package = validate.check_sdk(path.parent, source, report)
            elif name == "docs":
                validate.check_documentation(source, report)
            else:
                validate.check_arm(relative, report)
        reports[relative] = file_digest(path)
    return reports


def execution(args):
    from scripts.ci.verification_impact import git
    actual = git(ROOT, "rev-parse", "HEAD").decode().strip()
    checkout = os.environ.get("GITHUB_SHA") or actual
    head = args.head or checkout
    for oid in (checkout, head):
        require(re.fullmatch("[0-9a-f]{40}", oid), "expected full Git revision")
    require(args.event in ("pull_request", "push", "workflow_dispatch", "schedule", "merge_group"),
            "unexpected event")
    require(args.run_id.isdecimal() and args.attempt.isdecimal(), "invalid execution")
    source = dict(checkout=checkout, head=head, event=args.event, base=args.base,
                  run_id=args.run_id, attempt=args.attempt)
    return actual, source


def publish_worker(args, actual, source):
    rows = {row["id"]: row for row in obligations(ROOT)}
    require(args.worker in rows, "unknown worker")
    row = rows[args.worker]
    require(actual == source[row["revision"]], "worker checkout differs from event")
    if args.worker == "esp-hosted":
        from scripts.ci.verification_impact import select
        _, impact = select(ROOT, source["base"], source["head"], actual, source["event"])
        row["reports"] = hosted_reports(ROOT, source["event"], impact)
        require(row["reports"], "no hosted reports requested")
    reports = read_reports(ROOT / "build", row, source)
    receipt = result(row, source, args.plan, args.artifact,
                     args.sha256.removeprefix("sha256:"), reports)
    atomic_json(args.output / "result.json", receipt)


def run(args) -> None:
    from scripts.ci.verification_impact import git, select
    summary = args.output / "summary.json"
    if args.command == "gate":
        summary.unlink(missing_ok=True)
    if args.command == "result":
        (args.output / "result.json").unlink(missing_ok=True)
    actual, source = execution(args)
    source["tree"] = git(ROOT, "rev-parse", "HEAD^{tree}").decode().strip()
    if args.command == "result":
        publish_worker(args, actual, source)
        return
    require(source["checkout"] == actual, "gate checkout differs from event")
    scope, impact = select(ROOT, source["base"], source["head"], actual, source["event"])
    expected = plan(source, scope, impact)
    sha = digest(expected)
    if args.command == "plan":
        atomic_json(args.output / "plan.json", expected)
        if args.github_output:
            with args.github_output.open("a", encoding="utf8") as stream:
                for name, value in scope.items():
                    print(name + "=" + str(value).lower(), file=stream)
                profiles = [Path(path).parent.relative_to("esp-hosted").as_posix()
                            for row in expected["obligations"] if row["id"] == "esp-hosted"
                            for path in row["reports"]]
                print("hosted=" + " ".join(profiles), file=stream)
                matrix = assembly_chunks.matrix(expected["obligations"])
                print("assemblies=" + json.dumps(matrix, separators=(",", ":")), file=stream)
                print("plan=" + sha, file=stream)
        print(sha, impact["mode"], len(expected["obligations"]), "required")
        return
    require(args.plan == sha, "recomputed plan differs from change detection")
    receipts = []
    for directory in sorted((args.output / "receipts").iterdir()):
        path = directory / "result.json"
        require(directory.is_dir() and list(directory.iterdir()) == [path],
                "expected one result in each artifact")
        data = load_json(path)
        require(directory.name == "verification-" + str(data.get("id")),
                "incorrect artifact identity")
        receipts.append(data)
    checked = aggregate(expected, receipts)
    atomic_json(summary, checked)
    print(sha, len(receipts), "completed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("plan", "result", "gate"))
    parser.add_argument("--base", default=os.getenv("NEXUS_CHANGE_BASE", ""))
    parser.add_argument("--head", default=os.getenv("NEXUS_CHANGE_HEAD"))
    parser.add_argument("--event", default=os.getenv("GITHUB_EVENT_NAME", "push"))
    parser.add_argument("--run-id", default=os.getenv("GITHUB_RUN_ID", str(os.getpid())))
    parser.add_argument("--attempt", default=os.getenv("GITHUB_RUN_ATTEMPT", "1"))
    parser.add_argument("--plan", default=os.getenv("VERIFICATION_PLAN", ""))
    parser.add_argument("--worker", default=os.getenv("VERIFICATION_WORKER"))
    parser.add_argument("--artifact", default=os.getenv("VERIFICATION_ARTIFACT"))
    parser.add_argument("--sha256", default=os.getenv("VERIFICATION_DIGEST", ""))
    parser.add_argument("--output", type=Path, default=ROOT / "build/verification")
    parser.add_argument("--github-output", type=Path)
    try:
        run(parser.parse_args())
    except (ValueError, KeyError, TypeError, OSError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
