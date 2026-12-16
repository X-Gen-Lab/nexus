"""Execute independent unittest modules in isolated interpreter processes."""

import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import signal
import sys
import tempfile
import threading

from tools.dev import build_lock, process

COUNTS = ("discovered", "executed", "skipped", "failures", "errors",
          "expected_failures", "unexpected_successes")


def inventory(root, suite, interpreter, environment):
    """Discover one whole domain without leaking its imports to other domains."""
    with tempfile.TemporaryDirectory(prefix="nexus-unittest-inventory-") as temp:
        path = Path(temp) / "inventory.json"
        completed = process.run(
            [interpreter, "-B", "-X", "utf8", "-m", "tools.testing.module_workers",
             "--discover", suite, path], cwd=root, env=environment,
            stage="discover-" + suite, reject_background=True)
        if completed.returncode or not path.is_file():
            raise ValueError(f"Discovery of {suite} exited {completed.returncode}\n" +
                             completed.stdout + completed.stderr)
        result = json.loads(path.read_text())
        check_identities(result)
        return result


def check_identities(modules):
    """Require globally unique case identities within a single domain."""
    ids = [case for group in modules.values() for case in group]
    if not ids:
        raise ValueError("Tool suite discovers zero tests")
    if (any(not isinstance(case, str) or not case for case in ids)
            or len(set(ids)) != len(ids)):
        raise ValueError("Invalid or duplicate unittest identities")


def module_digests(modules):
    return {name: hashlib.sha256(json.dumps(ids).encode()).hexdigest()
            for name, ids in modules.items()}


def historical_durations(directory, suite):
    """Read optional scheduling hints independently of the current evidence."""
    path = Path(directory) / f"tools-{suite}.json"
    try:
        if not path.is_file():
            return {}
        history = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, RecursionError):
        return {}
    if not isinstance(history, dict) or history.get("suite") != suite:
        return {}
    durations = history.get("module_durations_seconds")
    if not isinstance(durations, dict) or any(
            type(seconds) not in (int, float) or not 0 <= seconds < float("inf")
            for seconds in durations.values()):
        return {}
    return durations


def run(suite, selected, jobs, *, root, directory, full):
    """Schedule a validated selection without loading the parent runner."""
    requested = process.positive_integer(jobs, "module workers")
    allocation = process.parallel_jobs(os.environ, default=jobs)
    count = min(requested, allocation, len(selected))
    env = process.execution_environment(os.environ, jobs=allocation // count)
    env["CTEST_PARALLEL_LEVEL"] = env["NEXUS_BUILD_JOBS"]
    env.pop("NEXUS_TOOL_JOBS", None)
    history = env.pop("NEXUS_TOOL_HISTORY", None)
    # Index before sorting so receipts retain discovery order. A stable sort
    # also keeps ties and previously unseen modules in their original order.
    queue = list(enumerate(selected))
    if history:
        costs = historical_durations(history, suite)
        queue.sort(key=lambda item: costs.get(item[1], 0), reverse=True)
    # Sibling processes must acquire their own build locks before writing.
    env.pop(build_lock.LEASES, None)
    cancel = threading.Event()
    interrupted = False
    previous = {}

    def interrupt(signum, frame):
        nonlocal interrupted
        interrupted = True
        cancel.set()

    def module(name):
        if cancel.is_set():
            return None
        relative = Path(name).relative_to(directory)
        path = scratch / relative.with_suffix(".json")
        path.parent.mkdir(parents=True, exist_ok=True)
        # Decode repository inputs as UTF-8 without changing child command environments.
        completed = process.run(
            [sys.executable, "-B", "-X", "utf8", "-m", "tools.testing.module_workers",
             suite, name, str(path), "full" if full else "selected"],
            cwd=root, env=env, log=path.with_suffix(".log"),
            stage=name, cancel_event=cancel, reject_background=True)
        if completed.returncode:
            if completed.returncode == 130 and cancel.is_set():
                return None
            cancel.set()
            raise ValueError(f"{name} exited {completed.returncode}\n" +
                             completed.stdout + completed.stderr)
        record = json.loads(path.read_text())
        if (record.get("status") != "passed" or record.get("suite") != suite
                or record.get("files") != [name]
                or not isinstance(record.get("case_ids"), list)
                or any(type(record.get(field)) is not int for field in COUNTS)
                or any(record[field] for field in COUNTS[2:])
                or record.get("executed") != len(record["case_ids"])
                or record.get("discovered") != record["executed"]):
            raise ValueError("Incomplete module receipt for " + name)
        # The existing process receipt includes startup, imports and class
        # fixtures that unittest case timings intentionally do not measure.
        record["process_duration_seconds"] = json.loads(
            completed.receipt_path.read_text())["duration_seconds"]
        return record

    with tempfile.TemporaryDirectory(prefix="nexus-tool-modules-") as temp:
        scratch = Path(temp)
        if threading.current_thread() is threading.main_thread():
            for sig in (signal.SIGINT, signal.SIGTERM):
                previous[sig] = signal.signal(sig, interrupt)
        try:
            # Every module executes complete discovery with its own process
            # state, including class fixtures and unittest fail-fast handling.
            with concurrent.futures.ThreadPoolExecutor(max_workers=count) as pool:
                futures = {pool.submit(module, name): i for i, name in queue}
                records = [None] * len(selected)
                try:
                    for future in concurrent.futures.as_completed(futures):
                        records[futures[future]] = future.result()
                finally:
                    cancel.set()
        finally:
            for sig, handler in previous.items():
                signal.signal(sig, handler)
    if interrupted or any(record is None for record in records):
        raise ValueError("Tool module execution cancelled")
    summary = {field: sum(record[field] for record in records) for field in COUNTS}
    modules = {name: record["case_ids"] for name, record in zip(selected, records)}
    check_identities(modules)
    slowest = sorted((item for record in records for item in
                      record["slowest_tests"]),
                     key=lambda item: item["duration_seconds"], reverse=True)
    summary.update(suite=suite, qualification=False, status="passed",
                   scope="full-tool-domain" if full else "commit-tools",
                   slowest_tests=slowest[:10], workers=count,
                   module_durations_seconds={name: r["process_duration_seconds"]
                                             for name, r in zip(selected, records)},
                   case_ids=modules, modules=module_digests(modules))
    if history:
        summary["history_hits"] = sum(name in costs for name in selected)
        summary["first_submitted"] = [name for _, name in queue[:count]]
    if not full:
        summary["files"] = selected
    return summary


if __name__ == "__main__":
    from tools.testing import run_tool_tests as runner
    if sys.argv[1] == "--discover":
        scope, output = sys.argv[2:]
        result = runner._inventory(scope)
    else:
        scope, filename, output, discovery = sys.argv[1:]
        result = runner.execute_directory(
            runner.ROOT / runner.CI_SUITES[scope], scope, files=[filename],
            allow_empty_module=discovery == "full")
    Path(output).write_text(json.dumps(result))
