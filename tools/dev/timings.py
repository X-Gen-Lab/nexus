"""Summarize execution receipts and report advisory feedback latency."""

from __future__ import annotations

import argparse
from datetime import datetime
import json
from pathlib import Path
import re
import sys

from tools.evidence.common import load_json

MAXIMUM_RECEIPTS = 10000
OUTCOMES = {"completed", "timed_out", "cancelled", "launch_failed", "running"}
TARGET_SECONDS = {"module": 30, "incremental": 180, "commit": 300,
                  "pr-warm": 900, "pr-cold": 1500, "integration": 4500}


def _cost(value):
    return type(value) in (int, float) and 0 <= value <= sys.float_info.max


def latency(target, seconds, successful):
    """An unsuccessful or unfinished run cannot establish a feedback time."""
    if not isinstance(target, str) or target not in TARGET_SECONDS or type(successful) is not bool:
        raise ValueError("Unknown timing target or outcome")
    if seconds is not None and not _cost(seconds):
        raise ValueError("Invalid elapsed time")
    limit = TARGET_SECONDS[target]
    status = "unavailable"
    if successful and seconds is not None:
        status = "within_target" if seconds <= limit else "over_target"
    return dict(target=target, elapsed_seconds=seconds, limit_seconds=limit, status=status)


def _pr_summary(paths, target):
    """Measure the span of exported Actions runs, including initial queuing."""
    def identifier(record, key):
        value = record.get(key) if isinstance(record, dict) else None
        if type(value) is not int or value < 1:
            raise ValueError("Invalid workflow identity " + key)
        return value

    def timestamp(value):
        if isinstance(value, str):
            stamp = datetime.fromisoformat(value)
            if stamp.tzinfo is not None:
                return stamp
        raise ValueError("Expected an Actions timestamp with a timezone")

    runs, starts, ends = {}, [], []
    repositories, requests = set(), set()
    head = None
    for path in paths:
        data = load_json(path)
        if not isinstance(data, dict):
            raise ValueError("Expected a workflow run object")
        if "repository" in data:
            repositories.add(identifier(data["repository"], "id"))
        linked = data.get("pull_requests", [])
        if not isinstance(linked, list):
            raise ValueError("Expected a list of linked pull requests")
        requests.update(identifier(pr, "number") for pr in linked)
        if len(repositories) > 1 or len(requests) > 1:
            raise ValueError("Workflow runs must belong to the same repository and PR")
        name, sha, run = data.get("name"), data.get("head_sha"), identifier(data, "id")
        if (data.get("event") != "pull_request" or name not in ("CI", "Security Analysis")
                or name in runs
                or any(row["id"] == run for row in runs.values())
                or not isinstance(sha, str) or not re.fullmatch("[0-9a-f]{40}", sha)
                or (head is not None and sha != head)):
            raise ValueError("Expected distinct PR workflows for one source commit")
        head = sha
        starts.append(timestamp(data.get("created_at")))
        if data.get("status") == "completed":
            ends.append(timestamp(data.get("updated_at")))
            if ends[-1] < starts[-1]:
                raise ValueError("Workflow finished before it was created")
        runs[name] = dict(id=run, status=data.get("status"), conclusion=data.get("conclusion"))
    if "CI" not in runs:
        raise ValueError("PR latency requires the CI workflow run")
    elapsed = (max(ends) - min(starts)).total_seconds() if len(ends) == len(runs) else None
    success = all(row["conclusion"] == "success" for row in runs.values())
    return dict(schema=1, kind="pr_workflow_costs", qualification=False,
                scope="selected PR runs only, cache label supplied by caller",
                head_sha=head, runs=runs, latency=latency(target, elapsed, success))


def _phase(command):
    """Conservative display grouping; original stage and argv remain present."""
    words = [str(item).replace("\\", "/") for item in command]
    names = {word.rsplit("/", 1)[-1] for word in words}
    if any("tools/documentation/" in word for word in words):
        return "documentation"
    if any("source_sdk" in word or word.endswith("test_source_sdk.py")
           for word in words):
        return "sdk"
    if "dependencies.py" in names or "install_dev_tools.py" in names:
        return "preparation"
    if names & {"ctest", "ctest.exe"} or "unittest" in words:
        return "test"
    if names & {"cmake", "cmake.exe"}:
        return "compile" if "--build" in words else "configure"
    return "other"


def _receipts(paths):
    def canonical(value):
        path = Path(value).absolute()
        if any(item.is_symlink() for item in (path, *path.parents)):
            raise ValueError("Receipt discovery does not follow symlinks")
        return path.resolve()

    candidates = set()
    for value in paths:
        path = canonical(value)
        if path.is_dir():
            for candidate in path.rglob("receipt.json"):
                candidates.add(canonical(candidate))
                if len(candidates) > MAXIMUM_RECEIPTS:
                    raise ValueError("Select at most 10000 attempt receipts")
        else:
            data = load_json(path)
            candidates.add(canonical(data.get("attempt_receipt", path)))
    if not candidates:
        raise ValueError("No actual attempt receipts were selected")
    if len(candidates) > MAXIMUM_RECEIPTS:
        raise ValueError("Too many attempt receipts")
    return sorted(candidates)


def _resource_usage(value):
    """Admit wait accounting without inventing a process-tree peak."""
    if value is None:
        return None
    fields = {"method", "scope", "user_cpu_seconds", "system_cpu_seconds",
              "maximum_process_rss_bytes"}
    if (not isinstance(value, dict) or set(value) != fields
            or value["method"] != "linux_wait4"
            or value["scope"] != "waited_process_and_reaped_descendants"):
        raise ValueError("Unknown resource observation scope or method")
    for name in ("user_cpu_seconds", "system_cpu_seconds"):
        if not _cost(value[name]):
            raise ValueError("Invalid observed CPU cost")
    if (type(value["maximum_process_rss_bytes"]) is not int
            or value["maximum_process_rss_bytes"] < 0):
        raise ValueError("Invalid observed maximum process RSS")
    return value


def _check_outer_command(target, attempts):
    """A single hook or test process cannot time an entire commit or integration."""
    if len(attempts) != 1:
        raise ValueError("Select one outer command for " + target)
    command = attempts[0]["command"]
    program = Path(command[0].replace("\\", "/")).name.lower().removesuffix(".exe")
    if target == "commit":
        excluded = {"--dry-run", "--short", "--porcelain", "--long", "--null", "--no-verify"}
        if (program != "git" or command[1:2] != ["commit"]
                or any(arg.split("=", 1)[0] in excluded or re.match(r"^-[aAcisoqv]*[nz]", arg)
                       for arg in command[2:])):
            raise ValueError("Measure one git commit receipt including its hooks")
    else:
        args = command[1:]
        while args and args[0] in ("-B", "-I", "-u"):
            args = args[1:]
        profiles = [arg.partition("=")[2] if "=" in arg else value
                    for arg, value in zip(args, args[1:] + [""])
                    if arg.partition("=")[0] == "--profile"]
        script = ("scripts", "ci", "verification.py")
        if (not re.fullmatch(r"python(?:3(?:\.\d+)?)?", program) or len(args) < 2
                or Path(args[0].replace("\\", "/")).parts[-3:] != script
                or args[1] != "execute" or profiles != ["integration"]
                or {"-h", "--help"}.intersection(args)):
            raise ValueError("Measure the outer verification.py execute --profile integration")


def summarize(paths, *, target=None):
    """Use monotonic cost and wall interval union, never summed wall."""
    if target in ("pr-warm", "pr-cold"):
        return _pr_summary(paths, target)
    attempts, phases, outcomes, intervals = [], {}, {}, []
    for path in _receipts(paths):
        data = load_json(path)
        if type(data.get("schema")) is not int or data["schema"] != 1:
            raise ValueError("Unsupported execution receipt schema")
        stage, command = data.get("stage"), data.get("command")
        if (not isinstance(stage, str) or not stage
                or not isinstance(command, list) or not command
                or any(not isinstance(word, str) for word in command)):
            raise ValueError("Receipt needs original stage and command")
        outcome = data.get("outcome")
        if outcome not in OUTCOMES:
            raise ValueError("Unknown execution receipt outcome")
        usage = _resource_usage(data.get("resource_usage"))
        if usage is not None and outcome != "completed":
            raise ValueError("Incomplete execution cannot claim accounting")
        start, finish = data.get("started_ns"), data.get("finished_ns")
        duration, code = data.get("duration_seconds"), data.get("exit_code")
        if type(start) is not int or not _cost(start):
            raise ValueError("Invalid execution receipt start")
        if outcome == "running":
            if any(value is not None for value in (finish, duration, code)):
                raise ValueError("Running receipt cannot contain final cost")
        else:
            if (type(finish) is not int or not _cost(finish) or finish < start or
                    not _cost(duration) or type(code) is not int):
                raise ValueError("Invalid completed execution receipt cost")
            expected = {"timed_out": 124, "cancelled": 130,
                        "launch_failed": 127}
            if outcome in expected and code != expected[outcome]:
                raise ValueError("Receipt outcome and exit code disagree")
            intervals.append((start, finish))
        phase = _phase(command)
        entry = phases.setdefault(phase, {"attempts": 0, "seconds": 0.0,
                                          "failed": 0, "incomplete": 0})
        entry["attempts"] += 1
        entry["seconds"] += duration or 0
        entry["failed"] += int(code is not None and code != 0)
        entry["incomplete"] += int(outcome == "running")
        outcomes[outcome] = outcomes.get(outcome, 0) + 1
        attempts.append({"receipt": str(path), "stage": stage, "phase": phase,
                         "command": command, "outcome": outcome,
                         "exit_code": code,
                         "duration_seconds": duration,
                         "resource_usage": usage})
    merged = []
    for start, finish in sorted(intervals):
        if merged and start <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], finish)
        else:
            merged.append([start, finish])
    measured = [row["resource_usage"] for row in attempts
                if row["resource_usage"] is not None]
    result = {
        "schema": 1, "kind": "development_receipt_costs",
        "qualification": False,
        "scope": ("selected receipt values only; raw outputs are not verified; "
                  "running costs and unobserved stages unknown"),
        "attempt_count": len(attempts), "outcomes": outcomes,
        "incomplete_attempts": outcomes.get("running", 0),
        "cumulative_attempt_seconds": sum(
            row["seconds"] for row in phases.values()),
        "observed_wall_seconds": sum(
            end - start for start, end in merged) / 1e9,
        "wall_clock_note": ("interval union excludes idle gaps; "
                            "assumes a shared stable host clock"),
        "cpu_seconds": None, "peak_rss_bytes": None, "cache_hits": None,
        "measured_resource_attempts": len(measured),
        "maximum_observed_process_rss_bytes": max(
            (row["maximum_process_rss_bytes"] for row in measured),
            default=None),
        "unobserved_metrics": ("CPU is per waited attempt; nested attempts can "
                               "overlap accounting. No aggregate CPU, parallel "
                               "tree peak RSS or cache counters are inferred. "
                               "Historical/interrupted costs stay unknown."),
        "phases": phases, "attempts": attempts,
    }
    if target in ("commit", "integration"):
        _check_outer_command(target, attempts)
    if target:
        elapsed = None if result["incomplete_attempts"] else (merged[-1][1] - merged[0][0]) / 1e9
        success = all(row["exit_code"] == 0 for row in attempts)
        result["latency"] = latency(target, elapsed, success)
    return result


def _print_costs(result):
    print("Phase                 Attempts   Cumulative s  Failed  Incomplete")
    for phase, data in sorted(result["phases"].items()):
        print(f"{phase:21} {data['attempts']:8} {data['seconds']:14.3f}"
              f" {data['failed']:7} {data['incomplete']:11}")
    print(f"Observed wall union: {result['observed_wall_seconds']:.3f}s; "
          f"resource observations: {result['measured_resource_attempts']}; "
          "aggregate CPU/tree RSS/cache unknown; development only")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("inputs", nargs="+", type=Path,
                        help="attempt receipts or exported Actions run JSON for PRs")
    parser.add_argument("--json", type=Path)
    parser.add_argument("--target", choices=TARGET_SECONDS,
                        help="advisory wall-time target, verify PR cache state separately")
    arguments = parser.parse_args(argv)
    result = summarize(arguments.inputs, target=arguments.target)
    if "phases" in result:
        _print_costs(result)
    if "latency" in result:
        cost = result["latency"]
        seconds = cost["elapsed_seconds"]
        value = "unknown" if seconds is None else f"{seconds:.3f}s"
        print(f"Advisory {cost['target']}: {value} / {cost['limit_seconds']}s "
              f"({cost['status']})")
    if arguments.json:
        with arguments.json.open("x", encoding="utf-8") as stream:
            json.dump(result, stream, indent=2)
            stream.write("\n")
    return 0
