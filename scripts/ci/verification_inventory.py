"""Discover stable verification identities without granting execution credit."""

from pathlib import Path, PurePosixPath, PureWindowsPath
import re

from scripts.ci import native_contracts, robot_consumer
from scripts.ci.qualification import evidence as qualification
from scripts.ci.qualification.receipts import TOOL_DOMAINS
from tools.evidence.common import load_json, regular_file, sha256_value
from tools.evidence.identity import canonical_digest
from tools.maintenance import consumer_profiles as sdk
from tools.testing import build_impact, run_tool_tests as tools


def _python(worker, detailed):
    instances, deferred = [], []
    suites = {**TOOL_DOMAINS, "docs": ("documentation",),
              "esp-hosted": ("esp-idf",)}[worker]
    for suite in suites:
        modules = tools.discover_modules(suite)
        if not modules or len(set(modules)) != len(modules):
            raise ValueError("missing or duplicate modules in " + suite)
        if detailed:
            cases = tools.discover_cases(suite)
            if set(modules) != cases.keys():
                raise ValueError("unittest module discovery differs in " + suite)
            instances.extend(f"unittest/{suite}/{case}"
                             for group in cases.values() for case in group)
        else:
            instances.extend(f"module/{suite}/{path}" for path in modules)
            deferred.append("unittest/" + suite)
    if worker == "docs":
        instances.extend(("docs/en", "docs/zh_CN"))
    return instances, deferred


def _sdk():
    for kind, spec in sdk.consumer_plan(sdk.FULL_CONSUMER_PACKAGES):
        if kind == "base":
            arm = spec[1]
        elif kind == "selected":
            arm = sdk.selected_domain(spec) == "arm-provider"
        else:
            arm = spec.arm
        mode = "arm" if arm else "native"
        yield f"sdk/{mode}/{sdk.consumer_name(kind, spec)}"
    for node in robot_consumer.node_names():
        yield "robot/" + node


def _relative(value):
    path = PurePosixPath(value)
    if (not path.parts or path.as_posix() != value or ".." in path.parts
            or PureWindowsPath(value).anchor or "\\" in value):
        raise ValueError("expected repository-relative inventory path")
    return value


def _assemblies(cases):
    """Fixture names, not their placement in the current worker, identify work."""
    for case in cases:
        name = _relative(case["name"])
        if case["preset"]:
            yield "assembly/" + name
            continue
        command, = case["commands"]
        fixtures = [value for flag, value in zip(command, command[1:]) if flag == "--fixture"]
        if not fixtures or len(fixtures) != command.count("--fixture"):
            raise ValueError("missing provider fixtures for " + name)
        for fixture in fixtures:
            yield f"assembly/{name}/{_relative(fixture)}"


def _native(build, preset, detailed):
    output = build / preset / "tdd"
    plan = output / "ctest-plan.txt"
    if not detailed or not plan.exists():
        return [], [preset + "/ctest", preset + "/gtest"]
    binaries = native_contracts.google_binaries(output.parent)
    ctest = load_json(plan, max_bytes=64 << 20)
    _, independent = native_contracts.ctest_names(ctest, binaries, output.parent)
    names = []
    for item in independent:
        args = [arg.replace(str(build.parent), "$ROOT") for arg in item["arguments"]]
        suffix = "/" + canonical_digest(args) if args else ""
        names.append(f"{preset}/c/{item['name']}{suffix}")
    for index, binary in enumerate(binaries):
        listing = regular_file(output / f"discovery-{index}.txt")
        cases = native_contracts.discovered_cases(listing.read_text(encoding="utf8"))
        names.extend(f"{preset}/gtest/{binary.name}/{suite}.{case}" for suite, case in cases)
    return names, []


def _analysis(build, name, detailed):
    tool = "clang-tidy" if name == "tidy" else name
    path = build / "quality" / (tool + ".schedule.json")
    if not detailed or not path.exists():
        return [], [name + "/contexts"]
    schedule = load_json(path, max_bytes=64 << 20)
    if schedule["kind"] != name:
        raise ValueError("wrong analyzer schedule for " + name)
    return [f"{name}/{_relative(row['source'])}/{sha256_value(row['context_id'])}"
            for row in schedule["contexts"]], []


def _worker(root, row, detailed):
    name = row["id"]
    runner = qualification.contract(row)["runner"]
    if row.get("runner", runner) != runner:
        raise ValueError("wrong verification runner for " + name)
    if runner == "assembly":
        if not re.fullmatch(r"(?:provider|feature|arm)-[1-9][0-9]*", name):
            raise ValueError("wrong assembly worker " + name)
        return list(_assemblies(row["cases"])), []
    if name in TOOL_DOMAINS or name in ("docs", "esp-hosted"):
        if root.resolve() != tools.ROOT:
            raise ValueError("unittest checkout differs from inventory")
        instances, deferred = _python(name, detailed)
        if name == "esp-hosted":
            if not row["reports"]:
                raise ValueError("empty hosted assembly inventory")
            instances.extend(_relative(path).removesuffix("/report.json") for path in row["reports"])
        return instances, deferred
    if runner == "ctest":
        return _native(root / "build", name, detailed)
    if name in ("tidy", "cppcheck"):
        return _analysis(root / "build", name, detailed)
    if name == "sdk":
        return list(_sdk()), []
    if name == "arm-empty":
        _, assemblies = build_impact.frozen_assemblies(root, "HEAD")
        if "assemblies" in row:
            from scripts.ci.qualification.evidence import CRC_ASSEMBLY
            if row["assemblies"] != [CRC_ASSEMBLY] or CRC_ASSEMBLY not in assemblies:
                raise ValueError("unreviewed ARM discovery scope")
            assemblies = row["assemblies"]
        return ["arm-empty/" + path for path in assemblies], []
    if detailed and name in ("arch", "threadx", "os-security"):
        from scripts.ci.qualification.arm import instances
        return [entry for path in row["reports"] for entry in instances(path)], []
    if name in ("arch", "threadx", "os-security", "style"):
        return ["report/" + _relative(path) for path in row["reports"]], []
    raise ValueError("unknown verification worker " + name)


def inventory(root: Path, rows: list[dict], *, detailed: bool = False) -> dict:
    """Expand declarations and available native lists. Missing lists stay explicit."""
    workers, seen = {}, set()
    for row in rows:
        name = row.get("id") if isinstance(row, dict) else None
        if not isinstance(name, str) or not name or name in workers:
            raise ValueError("missing or duplicate verification worker")
        try:
            instances, deferred = _worker(root, row, detailed)
        except (KeyError, TypeError, AttributeError) as error:
            raise ValueError("invalid verification inventory for " + name) from error
        if not instances and not deferred:
            raise ValueError("empty verification inventory for " + name)
        for item in instances:
            if item in seen:
                raise ValueError("duplicate verification instance " + item)
            seen.add(item)
        workers[name] = dict(instances=sorted(instances), deferred=sorted(deferred))
    if not workers:
        raise ValueError("empty verification worker set")
    return workers
