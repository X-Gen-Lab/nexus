"""Execute a locally regenerated verification plan on bounded, disjoint workers."""

from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from graphlib import TopologicalSorter
import os
from pathlib import Path
import signal
import subprocess
import threading
import time

from scripts.ci import verification_commands
from scripts.ci.qualification import evidence as qualification
from scripts.ci.qualification.receipts import TOOL_DOMAINS
from tools.dev import process
from tools.evidence.common import atomic_json, digest, identifier, load_json
from tools.evidence.identity import canonical_digest


def arm(root, output, *, jobs, fast=False):
    from scripts.ci.native_contracts import environment, execute
    from tools.testing.arm_links import affected_arm_links
    from tools.testing.build_impact import frozen_assemblies

    tree, assemblies = frozen_assemblies(root, "HEAD")
    if not assemblies:
        raise ValueError("empty full ARM inventory")
    names = sorted(assemblies)
    if fast:
        assembly = qualification.CRC_ASSEMBLY
        parent = load_json(output.parent / "plan.json", max_bytes=64 << 20)
        planned = [r.get("assemblies") for r in parent["obligations"] if r["id"] == "arm-empty"]
        if (parent["profile"] != "fast" or parent["impact"]["mode"] != "private-crc"
                or parent["source"]["tree"] != tree or planned != [[assembly]]
                or assembly not in assemblies):
            raise ValueError("missing fast ARM consumer plan")
        names = [assembly]
    output.mkdir(parents=True, exist_ok=False)
    env = process.execution_environment(environment(), jobs=jobs)
    selection = affected_arm_links(root, names, env, output, execute, tree=tree)
    if selection["assemblies"] != names:
        raise ValueError("incomplete planned ARM selection")
    for name, image in zip(selection["assemblies"], selection["links"], strict=True):
        folder = root / "build/affected-arm" / Path(name).with_suffix("")
        image["manifest_sha256"] = digest(folder / "bin/nexus_firmware.manifest.json")
    atomic_json(output / "links.json", dict(tree=tree, assemblies=selection["assemblies"],
                                            links=selection["links"]))


def _environment(root, name, jobs, source):
    env = process.execution_environment(os.environ, jobs=jobs)
    env["NEXUS_TOOL_JOBS"] = str(jobs)
    if name != "arm-empty" and name.startswith(("provider-", "arm-", "feature-")):
        env.update(GITHUB_SHA=source["checkout"], GITHUB_RUN_ID=source["run_id"],
                   GITHUB_RUN_ATTEMPT=source["attempt"])
    if name in TOOL_DOMAINS:
        env["NEXUS_TOOL_NATIVE_DATABASE"] = str(root / "build/native-debug/compile_commands.json")
    if name == "esp-hosted":
        for key in ("CC", "CXX", "LD_LIBRARY_PATH"):
            env.pop(key, None)
        if env.get("IDF_PYTHON_ENV_PATH"):
            env["PATH"] = env["IDF_PYTHON_ENV_PATH"] + "/bin" + os.pathsep + env["PATH"]
    return env


def _run(root, output, execution, row, jobs, started, cancelled):
    source = execution["source"]
    name = row["id"]
    result = dict(id=name, status="fail", started_ns=started, commands=[], exit_code=None)
    try:
        commands = verification_commands.commands(root, output, row, jobs)
        if not commands:
            raise ValueError("empty command plan")
        env = _environment(root, name, jobs, source)
        for i, argv in enumerate(commands):
            log = output / "logs" / name / f"{i}.log"
            stage = f"verification/{execution['plan']}/{name}/{i}"
            child = process.run(argv, cwd=root, env=env, log=log, stage=stage,
                                cancel_event=cancelled, reject_background=True)
            result["exit_code"] = child.returncode
            result["commands"].append(digest(child.receipt_path))
            if child.returncode:
                result.update(diagnostic=f"exit {child.returncode}, see {log}")
                if child.returncode in (124, 127, 130):
                    result.update(status="blocked")
                return result
        directory = qualification.report_root(root, output, row)
        reports = qualification.read_reports(directory, row, source, root=root)
        result.update(status="pass", reports=reports)
    except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError,
            subprocess.SubprocessError) as error:
        result.update(diagnostic=str(error))
        if not result["commands"] or isinstance(error, FileNotFoundError):
            result.update(status="blocked")
    finally:
        result["finished_ns"] = time.time_ns()
    return result


def _schedule(rows):
    needs = {identifier(row["id"]): set(row["prerequisites"]) - {"changes"} for row in rows}
    if not needs or len(needs) != len(rows) or any(not deps <= needs.keys() for deps in needs.values()):
        raise ValueError("empty, duplicate or unknown verification dependency")
    order = list(TopologicalSorter(needs).static_order())
    seconds = {row["id"]: row.get("estimated_seconds") or 1 for row in rows}
    # Include downstream latency so prerequisites of long jobs enter the queue early.
    for name in reversed(order):
        seconds[name] += max((seconds[k] for k, deps in needs.items() if name in deps), default=0)
    return needs, sorted(order, key=lambda key: -seconds[key])


def execute(root, output, plan, *, jobs, workers):
    """No retries or reuse of prior results. Incomplete workers remain visible on interruption."""
    jobs = process.positive_integer(jobs, "jobs")
    workers = process.positive_integer(workers, "workers")
    rows = plan["obligations"]
    needs, order = _schedule(rows)
    if workers > jobs or (any("cases" in row for row in rows) and jobs // workers < 4):
        raise ValueError("insufficient build jobs per worker")
    selected = {row["id"]: row for row in rows}
    output.mkdir(parents=True, exist_ok=True)
    files = {p.name for p in output.iterdir()}
    path = output / "plan.json"
    if (files - {"inventory.json", "plan.json"} or
            ("plan.json" in files and canonical_digest(load_json(path, max_bytes=64 << 20))
             != canonical_digest(plan))):
        raise ValueError("execution requires a fresh directory or its exact unexecuted plan")
    (output / "logs").mkdir(exist_ok=False)
    atomic_json(path, plan)
    states = {key: dict(id=key, status="pending") for key in selected}
    execution = dict(schema=1, kind="verification-execution", plan=canonical_digest(plan),
                     source=plan["source"], started_ns=time.time_ns(), jobs=jobs, workers=workers)

    def record():
        atomic_json(output / "execution.json", dict(execution, results=list(states.values())))

    cancelled = threading.Event()
    previous = {}
    if threading.current_thread() is threading.main_thread():
        for sig in (signal.SIGINT, signal.SIGTERM):
            previous[sig] = signal.signal(sig, lambda *_: cancelled.set())
    record()
    running = {}
    try:
        with ThreadPoolExecutor(max_workers=workers) as pool:
            while running or order:
                for key in order.copy():
                    deps = {states[k]["status"] for k in needs[key]}
                    if cancelled.is_set() or deps & {"fail", "blocked", "not_run"}:
                        states[key]["status"] = "not_run" if cancelled.is_set() else "blocked"
                    elif deps <= {"pass"} and len(running) < workers:
                        started = time.time_ns()
                        states[key].update(status="running", started_ns=started)
                        running[pool.submit(_run, root, output, execution, selected[key],
                                            jobs // workers, started, cancelled)] = key
                    else:
                        continue
                    order.remove(key)
                record()
                if running:
                    for future in wait(running, return_when=FIRST_COMPLETED).done:
                        key = running.pop(future)
                        states[key] = future.result()
                        print(key, states[key]["status"], states[key].get("diagnostic", ""), flush=True)
                    record()
        execution["finished_ns"] = time.time_ns()
        record()
    finally:
        for sig, handler in previous.items():
            signal.signal(sig, handler)
    return all(row["status"] == "pass" for row in states.values())
