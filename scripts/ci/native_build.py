"""Build disjoint Native target groups in one leased Ninja tree, then check the default build."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts.ci import scheduling
from tools.dev import dev, process
from tools.dev.build_lock import build_lock
from tools.evidence.common import atomic_json, digest, load_json
from tools.evidence.identity import canonical_digest


def native_plan(build, preset, shards, parallel):
    """Use Ninja's own default closure and per-target inputs, not source path heuristics."""
    def ninja(tool, *targets):
        return subprocess.check_output(
            [dev.executable("ninja"), "-t", tool, *targets], cwd=build,
            text=True, encoding="utf-8", timeout=120)

    graph = json.loads(ninja("compdb-targets", "all"))
    commands = {row["output"]: row for row in graph}
    if not commands or len(commands) != len(graph):
        raise ValueError("Missing or duplicate default Ninja outputs")
    rules = dict(line.rsplit(": ", 1) for line in ninja("targets", "all").splitlines())
    targets = {key: set() for key in sorted(commands) if "EXECUTABLE_LINKER" in rules[key]}
    if not targets or any(key.startswith("-") for key in targets):
        raise ValueError("Missing or invalid executable targets")
    for line in ninja("multi-inputs", *targets).splitlines():
        name, item = line.split("\t", 1)
        if item in commands:
            targets[name].add(item)

    entries = json.loads((build / "compile_commands.json").read_bytes())
    contexts, excluded = [], []
    for index, row in enumerate(entries):
        name = row["output"]
        actual = commands.get(name)
        if actual is not None and (actual["file"] != row["file"]
                                   or actual["directory"] != row["directory"]):
            raise ValueError("Compiler database and Ninja source differ: " + name)
        group = contexts if actual is not None else excluded
        group.append({"output": name, "compilation_index": index,
                      "identity": canonical_digest([preset, row, actual])})
    compiled = {name for name in commands if "_COMPILER__" in rules[name]}
    if compiled != {row["output"] for row in contexts}:
        raise ValueError("Default Ninja compilation outputs differ from database")
    costs, median = scheduling.history("native")
    custom = {key for key in commands if rules[key] == "CUSTOM_COMMAND"}
    rows = [{"output": key, "inputs": sorted(inputs), "measured": key in costs,
             "requires_default": bool(custom & inputs), "estimated_ms": costs.get(key, median)}
            for key, inputs in targets.items()]
    return scheduling.plan("native", parallel, shards, contexts, len(entries),
                           preset=preset, targets=rows, excluded=excluded,
                           graph_sha256=canonical_digest(commands),
                           database_sha256=digest(build / "compile_commands.json"))


def build_commands(plan):
    """Keep the complete default build even when a future target is not an executable."""
    common = ["--parallel", str(plan["parallel"])]
    for shard in plan["shards"][:-1]:
        yield common + ["--target", *shard["members"]], canonical_digest(shard)
    yield common, plan["graph_sha256"]


def logged_outputs(data, relevant):
    rows = data.decode().splitlines()
    outputs = [row.split("\t")[3] for row in rows if not row.startswith("#")]
    return [name for name in outputs if name in relevant]


def verify_schedule(preset, build):
    """Refuse a stale plan, cross-preset result or changed command before discovery."""
    path = build / "tdd/build-schedule.json"
    if not path.is_file():
        raise ValueError("Missing Native build schedule")
    record = load_json(path, max_bytes=64 << 20)
    scheduling.validate_schedule(record)
    current = native_plan(build, preset, record["requested_shards"], record["parallel"])
    if canonical_digest(current) != record["plan_sha256"]:
        raise ValueError("Native build schedule differs from current graph")
    relevant = {row["output"] for row in current["contexts"] + current["targets"]}
    observed = logged_outputs((build / ".ninja_log").read_bytes(), relevant)
    if sorted(observed) != sorted(relevant):
        raise ValueError("Ninja outputs differ from the fresh Native build schedule")
    for result, (args, unit) in zip(record["results"], build_commands(current), strict=True):
        receipt = Path(result["receipt"]["path"])
        if not receipt.resolve().is_relative_to(dev.ROOT / "build/quality/developer-commands"):
            raise ValueError("Unexpected Native command receipt path")
        command = [dev.executable("cmake"), "--build", "--preset", preset, *args]
        execution = scheduling.execution(receipt, command, result["index"], unit)
        if result != {**execution, "outputs": result["outputs"]}:
            raise ValueError("Native build schedule receipt changed")
        for name in result["outputs"]:
            if not (build / name).is_file():
                raise ValueError("Missing scheduled output: " + name)
    return record["plan_sha256"]


def run_build(args, build, env):
    """One fresh execution per instrumented output; ccache hits still produce Ninja edges."""
    path = build / "tdd/build-schedule.json"
    path.unlink(missing_ok=True)
    deadline = time.monotonic() + process.command_timeout(env)
    plan = native_plan(build, args.preset, args.shards, args.parallel)
    atomic_json(path, {**plan, "status": "planned"})
    relevant = {row["output"] for row in plan["contexts"] + plan["targets"]}
    log = build / ".ninja_log"
    previous = log.read_bytes() if log.exists() else b""
    results = []
    for index, (options, identity) in enumerate(build_commands(plan)):
        env["NEXUS_COMMAND_TIMEOUT"] = str(deadline - time.monotonic())
        code = dev.managed_action(args, options, env, build)
        if code:
            return int(code)
        command = [dev.executable("cmake"), "--build", "--preset", args.preset, *options]
        result = scheduling.execution(code.receipt_path, command, index, identity)
        current = log.read_bytes()
        if not current.startswith(previous):
            raise ValueError("Ninja execution log was replaced")
        result["outputs"] = sorted(logged_outputs(current[len(previous):], relevant))
        results.append(result)
        previous = current
    atomic_json(path, scheduling.completed(plan, results))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--preset", required=True, choices=(
        "native-debug", "native-release", "native-asan", "native-tsan"))
    parser.add_argument("--shards", type=int, default=4)
    parser.add_argument("--parallel", type=int, default=4)
    parser.set_defaults(action="build", record_provenance=False)
    args = parser.parse_args(argv)
    try:
        env = process.execution_environment(os.environ, jobs=args.parallel)
        local = dev.ROOT / ".venv" / ("Scripts" if os.name == "nt" else "bin")
        env["PATH"] = str(local) + os.pathsep + env.get("PATH", "")
        build = dev.command_build(args, [], dev.Presets(dev.ROOT, env))
        with build_lock(build):
            return run_build(args, build, env)
    except (OSError, ValueError, KeyError, IndexError, TypeError,
            subprocess.SubprocessError) as error:
        print(f"Native scheduling rejected: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
