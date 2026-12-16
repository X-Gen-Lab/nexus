"""Build a verification plan and join worker receipts for one checkout and attempt."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
if __package__ in (None, ""):
    sys.path.insert(0, str(ROOT))

from scripts.ci import assembly_chunks, verification_reports as validate
from scripts.ci.qualification import evidence as qualification
from scripts.ci.qualification.evidence import read_reports
from scripts.ci.qualification.receipts import TOOL_DOMAINS, aggregate, hosted_reports, require, result
from scripts.ci.check_required_jobs import required_jobs
from tools.evidence.common import atomic_json, digest as file_digest, load_json, sha256_value
from tools.evidence.identity import canonical_digest as digest

# Median local worker seconds from SW4/SW5 (363981e36) and B0S (893b86a37),
# eight build slots across two workers. These estimates only order work.
WORKER_SECONDS = {
    "style": 906, "docs": 92, "sdk": 422, "tidy": 260, "cppcheck": 732,
    "tools": 394, "integration": 255,
    "native-debug": 456, "native-release": 348, "native-asan": 876, "native-tsan": 507,
    "arch": 141, "threadx": 48, "os-security": 59,
    "arm-empty": 716, "esp-hosted": 193,
    "arm-1": 20, "arm-2": 22, "arm-3": 5, "arm-4": 6,
    "feature-1": 77, "feature-2": 182,
}


def obligations(root, *, profile="pr"):
    """Derive assembly cases from the same declarations as the workers."""
    rows = []

    def add(name, job, reports, **extra):
        rows.append(dict(id=name, job=job, reports=reports,
                         revision="head" if name in ("sdk", "style") else "checkout",
                         prerequisites=["changes"], **extra))

    add("style", "code-quality", ["quality/style-gate.json"])
    add("docs", "docs", ["documentation/documentation-build.json", "quality/docs-tests.json"])
    for worker, suites in TOOL_DOMAINS.items():
        add(worker, "tool-contracts", [f"quality/tools-{suite}.json" for suite in suites])
    add("sdk", "tool-contracts", ["quality/sdk-consumers/verification.json",
                                  "quality/robot/evidence/verification.json"])
    add("tidy", "code-quality", ["quality/clang-tidy.schedule.json"])
    if profile == "release":
        add("cppcheck", "code-quality", ["quality/cppcheck.schedule.json"])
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
        row.update(qualification.contract(row))
        row["estimated_seconds"] = (sum(assembly_chunks.provider_seconds(case["name"])
                                        for case in row.get("cases", ()) if not case["preset"])
                                    or WORKER_SECONDS.get(row["id"]))
    return rows


def plan(source, scope, impact, root=ROOT, *, profile="pr"):
    """Use the existing change policy for PRs. Local full profiles never filter work."""
    require(profile in qualification.PROFILES, "unknown verification profile")
    flags = {name: str(value).lower() for name, value in scope.items()}
    required = required_jobs(flags, source["event"])
    selected, excluded = [], {}
    rows = obligations(root, profile=profile)
    if profile != "pr":
        rows.append(dict(id="arm-empty", job="build-test", reports=["links.json"],
                         revision="checkout", prerequisites=["changes"],
                         estimated_seconds=WORKER_SECONDS.get("arm-empty"),
                         **qualification.contract({"id": "arm-empty"})))
    for row in rows:
        require(row.get("runner") and row.get("claims"), "unmapped verification runner")
        job = row["job"]
        active = required["build-test"] if row["id"] == "tidy" else required[job]
        if profile != "pr":
            active = profile in ("fast", "integration", "release") or (
                profile == "developer" and row["id"] == "native-debug")
            if active and profile == "developer":
                row.update(profile=profile, reports=row["reports"][:1])
        elif row["id"] == "esp-hosted" and active:
            row["reports"] = hosted_reports(root, source["event"], impact)
            active = bool(row["reports"])
        if active:
            row["reason"] = (f"mandatory {profile} contract" if profile != "pr" else
                             "required for every change" if row["id"] == "style" else
                             f"{job} required by {impact['mode']}")
            selected.append(row)
        else:
            excluded[row["id"]] = (f"outside {profile} feedback" if profile != "pr" else
                                  f"{impact['mode']} has no applicable {row['id']} inputs")
    if profile in ("fast", "integration", "release"):
        for row in selected:
            if row["id"] in ("tidy", "cppcheck", "tools"):
                row["prerequisites"].append("native-debug")
    return dict(schema=1, kind="verification-plan", source=source, scope=scope,
                policy=qualification.POLICY, profile=profile,
                impact=impact, obligations=selected, not_applicable=excluded)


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


def local_plan(profile, base, run_id, attempt, *, graph=None, graph_sha256=None):
    """Bind dirty developer work to its actual bytes, never to just the last commit."""
    from scripts.ci.verification_impact import select
    from tools.evidence.identity import observe_git_source

    snapshot = observe_git_source(ROOT)
    head = snapshot["commit"]
    source = dict(checkout=head, head=head, event="push", base=base,
                  run_id=run_id, attempt=attempt, **snapshot)
    scope, impact = select(ROOT, base, head, head, source["event"])
    if source["dirty"]:
        scope.update(code=True, tooling=True)
        impact.update(mode="full", history_verified=False)
        impact["fallbacks"].append("uncommitted inputs")
    expected = plan(source, scope, impact, profile=profile)
    if profile == "fast":
        from scripts.ci import verification_fast
        verification_fast.select(ROOT, expected, graph, graph_sha256)
    selected = {row["id"] for row in expected["obligations"]}
    for row in expected["obligations"]:
        if row["id"] == "integration":
            # Local workers share a checkout and the tool preparation. CI uses separate runners.
            row["prerequisites"].append("tools")
        if row["id"] == "style":
            row["base_ref"] = base if impact["history_verified"] else "HEAD^"
        if profile == "pr" and row["id"] in ("tidy", "tools") and "native-debug" in selected:
            row["prerequisites"].append("native-debug")
    return expected


def decide(output, trusted, *, graph=None, graph_sha256=None):
    path = output / "decision.json"
    path.unlink(missing_ok=True)
    prior = load_json(output / "plan.json", max_bytes=64 << 20)
    require(digest(prior) == sha256_value(trusted), "wrong plan digest")
    source = prior["source"]
    expected = local_plan(prior["profile"], source["base"], source["run_id"], source["attempt"],
                          graph=graph, graph_sha256=graph_sha256)
    decision = qualification.evaluate(ROOT, output, expected)
    if digest(expected) != trusted:
        decision["failures"].append("candidate or policy differs from frozen plan")
        decision["verdict"] = "FAIL"
    atomic_json(path, decision)
    print(decision["verdict"], decision["profile"], path, flush=True)
    return {"PASS": 0, "FAIL": 1, "BLOCKED": 2}[decision["verdict"]]


def local(args):
    from scripts.ci import verification_run
    from tools.dev import process
    from tools.dev.build_lock import build_lock

    started = time.monotonic()
    output = args.output.absolute()
    inputs = dict(graph=args.graph, graph_sha256=args.graph_sha256)
    if args.command == "qualify":
        prior = load_json(output / "plan.json", max_bytes=64 << 20)
        require(prior["profile"] != "fast" or args.event == "push", "fast is local feedback only")
        for key in ("profile", "run_id", "attempt", "base", "head"):
            requested = getattr(args, key)
            actual = prior["profile"] if key == "profile" else prior["source"][key]
            require(requested is None or requested == actual, key + " does not match the plan")
        if prior["profile"] == "hardware":
            return decide(output, args.plan, **inputs)
        with build_lock(ROOT / "build/verification-runtime"):
            return decide(output, args.plan, **inputs)
    jobs = process.parallel_jobs(os.environ, requested=args.jobs, default=4)
    if args.command == "arm":
        verification_run.arm(ROOT, output, jobs=jobs, fast=args.profile == "fast")
        return 0
    profile = args.profile or ("integration" if args.command == "inventory" else "developer")
    if args.command == "execute" and profile == "release":
        require(args.plan and (output / "plan.json").is_file(),
                "release execution requires a frozen release plan and --plan digest; "
                "use --profile integration for routine delivery")
    require(args.run_id.isdecimal() and args.attempt.isdecimal(), "invalid execution identity")
    expected = local_plan(profile, args.base, args.run_id, args.attempt, **inputs)
    require(not args.head or args.head == expected["source"]["checkout"],
            "head does not match the local checkout")
    sha = digest(expected)
    if args.command == "inventory":
        from scripts.ci.verification_inventory import inventory
        rows = expected["obligations"]
        workers = inventory(ROOT, rows, detailed=args.detailed)
        atomic_json(output / "inventory.json", dict(schema=1, kind="verification-inventory",
                    source=expected["source"], policy=expected["policy"], workers=workers,
                    obligations=rows, qualification=False))
        print(len(rows), "workers,", sum(len(r["instances"]) for r in workers.values()),
              "identities,", sum(len(r["deferred"]) for r in workers.values()), "deferred")
        return 0
    print(sha, profile, len(expected["obligations"]), "required", flush=True)
    if profile == "fast":
        impact = expected["impact"]
        print("feedback only", impact["mode"], *impact["fallbacks"], flush=True)
    if args.command == "plan":
        require(not args.github_output, "local profiles cannot replace the CI plan")
        require(not (output / "execution.json").exists(), "output belongs to an earlier run")
        atomic_json(output / "plan.json", expected)
        return 0
    require(not args.plan or args.plan == sha, "execution does not match the requested plan")
    if profile == "hardware":
        path = output / "plan.json"
        if path.exists():
            require(digest(load_json(path)) == sha, "different hardware plan")
        else:
            atomic_json(path, expected)
        return decide(output, sha, **inputs)
    require(profile == "developer" or not expected["source"]["dirty"],
            "qualification requires a clean checkout")
    with build_lock(ROOT / "build/verification-runtime"):
        verification_run.execute(ROOT, output, expected, jobs=jobs, workers=args.workers)
        status = decide(output, sha, **inputs)
    if profile == "integration":
        from tools.dev.timings import latency
        cost = latency(profile, time.monotonic() - started, status == 0)
        print(f"Integration {cost['elapsed_seconds']:.1f}s / {cost['limit_seconds']}s "
              f"({cost['status']}, advisory)")
    return status


def projection(args):
    from scripts.ci import impact_graph
    from scripts.ci.verification_impact import git

    if args.command == "graph":
        require(args.arm and args.ci, "provide both --arm and --ci evidence")
        graph = impact_graph.build(ROOT, args.base, args.arm, args.ci)
        atomic_json(args.output / "graph.json", graph)
        print(digest(graph), len(graph["images"]), "observed images")
        return 0
    require(args.graph and args.graph_sha256, "provide --graph and its trusted --graph-sha256")
    require(bool(args.full) == bool(args.affected), "both outcome maps are required for comparison")
    head = args.head or git(ROOT, "rev-parse", "HEAD").decode().strip()
    try:
        graph = load_json(args.graph, max_bytes=64 << 20)
    except (ValueError, OSError):
        graph = {}
    result = impact_graph.shadow(
        ROOT, graph, args.base, head, args.graph_sha256,
        full=load_json(args.full) if args.full else None,
        affected=load_json(args.affected) if args.affected else None)
    atomic_json(args.output / "shadow.json", result)
    print(len(result["selected"]), "shadow candidates, force_full =", result["force_full"])
    return 1 if args.full and result["force_full"] else 0


def run(args):
    from scripts.ci.verification_impact import git, select
    # Even an invalid invocation must retire the previous completion marker.
    marker = {"qualify": "decision.json", "result": "result.json", "gate": "summary.json"}
    if args.command in marker:
        (args.output / marker[args.command]).unlink(missing_ok=True)
    require(args.command == "shadow" or not (args.full or args.affected),
            "--full and --affected are only valid for shadow comparison")
    require(args.profile != "fast" or args.event == "push", "fast is local feedback only")
    if args.command != "qualify":
        defaults = dict(base=os.getenv("NEXUS_CHANGE_BASE", ""), head=os.getenv("NEXUS_CHANGE_HEAD"),
                        run_id=os.getenv("GITHUB_RUN_ID", str(os.getpid())),
                        attempt=os.getenv("GITHUB_RUN_ATTEMPT", "1"))
        for key, value in defaults.items():
            if getattr(args, key) is None:
                setattr(args, key, value)
    if args.command in ("graph", "shadow"):
        return projection(args)
    if (args.command in ("inventory", "execute", "qualify", "arm") or
            args.command == "plan" and args.profile):
        return local(args)
    require(not args.profile, "hosted CI always recomputes its own profile")
    summary = args.output / "summary.json"
    actual, source = execution(args)
    source["tree"] = git(ROOT, "rev-parse", "HEAD^{tree}").decode().strip()
    if args.command == "result":
        publish_worker(args, actual, source)
        return 0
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
        return 0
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
    return 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("command", choices=("inventory", "plan", "execute", "qualify",
                                             "graph", "shadow", "arm", "result", "gate"))
    parser.add_argument("--profile", choices=qualification.PROFILES,
                        help="execute defaults to developer (Native feedback). Use pr for changes, "
                             "integration for routine delivery, release with a frozen --plan for "
                             "release review. fast is CRC feedback only.")
    parser.add_argument("--detailed", action="store_true", help="expand available native test lists")
    parser.add_argument("--jobs", type=int, help="total build jobs, inherits NEXUS_BUILD_JOBS or 4")
    parser.add_argument("--workers", type=int, default=1, help="concurrent, disjoint local workers")
    parser.add_argument("--arm", type=Path, help="empty workload tree or receipt archive")
    parser.add_argument("--ci", type=Path, help="CI plan and assembly evidence directory")
    parser.add_argument("--graph", type=Path)
    parser.add_argument("--graph-sha256", help="trusted canonical graph digest")
    parser.add_argument("--full", type=Path, help="complete outcome map for shadow comparison")
    parser.add_argument("--affected", type=Path, help="independently run selected outcome map")
    parser.add_argument("--base")
    parser.add_argument("--head")
    parser.add_argument("--event", default=os.getenv("GITHUB_EVENT_NAME", "push"))
    parser.add_argument("--run-id")
    parser.add_argument("--attempt")
    parser.add_argument("--plan", default=os.getenv("VERIFICATION_PLAN", ""))
    parser.add_argument("--worker", default=os.getenv("VERIFICATION_WORKER"))
    parser.add_argument("--artifact", default=os.getenv("VERIFICATION_ARTIFACT"))
    parser.add_argument("--sha256", default=os.getenv("VERIFICATION_DIGEST", ""))
    parser.add_argument("--output", type=Path, default=ROOT / "build/verification")
    parser.add_argument("--github-output", type=Path)
    try:
        return run(parser.parse_args())
    except (ValueError, KeyError, TypeError, OSError, subprocess.SubprocessError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    sys.exit(main())
