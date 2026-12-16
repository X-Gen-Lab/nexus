"""Bounded subprocess execution with retained attempt-level evidence."""

import contextlib
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import threading
import time
import uuid


def positive_integer(value, name):
    """Reject unlimited or malformed execution budgets."""
    try:
        result = int(value)
    except (ValueError, TypeError) as error:
        raise ValueError(name + " must be a positive integer") from error
    if result < 1 or str(result) != str(value):
        raise ValueError(name + " must be a positive integer")
    return result


def parallel_jobs(environment, requested=None, *, default=2):
    """Resolve one invocation's allocation, not a machine-wide semaphore.

    An explicit caller allocation overrides inherited defaults. Otherwise the
    Nexus budget precedes CMake's budget, then the finite tool default applies.
    Independent simultaneous invocations require their orchestrator to divide
    the available capacity before launching them.
    """
    selected = (requested if requested is not None else
                environment.get("NEXUS_BUILD_JOBS",
                    environment.get("CMAKE_BUILD_PARALLEL_LEVEL", default)))
    return positive_integer(selected, "parallel job allocation")


def execution_environment(environment, *, jobs=None):
    """Bound nested Ninja defaults and propagate an explicit job allocation."""
    result = dict(environment)
    selected = parallel_jobs(result, requested=jobs)
    result["CMAKE_BUILD_PARALLEL_LEVEL"] = str(selected)
    if jobs is not None:
        result["NEXUS_BUILD_JOBS"] = str(selected)
    if "CTEST_PARALLEL_LEVEL" in result:
        positive_integer(result["CTEST_PARALLEL_LEVEL"], "CTEST_PARALLEL_LEVEL")
    return result


def development_environment(root, *, jobs=None):
    """Resolve developer tools and preset environment from the same checkout."""
    environment = execution_environment(os.environ, jobs=jobs)
    local_bin = root / ".venv" / ("Scripts" if os.name == "nt" else "bin")
    environment["PATH"] = str(local_bin) + os.pathsep + environment.get("PATH", "")
    return environment


def command_timeout(environment, default=1800):
    """The caller can select a finite deadline, never disable it."""
    value = float(environment.get("NEXUS_COMMAND_TIMEOUT", default))
    if not 0 < value < float("inf"):
        raise ValueError("NEXUS_COMMAND_TIMEOUT must be finite and positive")
    return value


def _linux_process(pid):
    """Bind a process identity to its kernel start time, never just its PID."""
    try:
        with open(f"/proc/{pid}/stat", encoding="utf-8") as stream:
            contents = stream.read()
        fields = contents.rsplit(")", 1)[1].split()
        return {"pid": pid, "parent": int(fields[1]),
                "group": int(fields[2]), "start_time": int(fields[19]),
                "state": fields[0]}
    except (OSError, ValueError, IndexError):
        return None


def _linux_snapshot_descendants(known, deadline=None):
    snapshot = {}
    with os.scandir("/proc") as entries:
        for entry in entries:
            if deadline is not None and time.monotonic() >= deadline:
                break
            if entry.name.isdecimal():
                identity = _linux_process(int(entry.name))
                if identity is not None:
                    snapshot[identity["pid"]] = identity
    active = {pid for pid, identity in known.items()
              if pid in snapshot and snapshot[pid]["start_time"] ==
              identity["start_time"]}
    changed = True
    while changed:
        changed = False
        for pid, identity in snapshot.items():
            if pid not in active and identity["parent"] in active:
                known[pid] = identity
                active.add(pid)
                changed = True


def _linux_descendants(known, deadline=None):
    """Walk owned child lists; kernels without them use one PPID snapshot."""
    pending = list(known)
    visited = set()
    while pending:
        if deadline is not None and time.monotonic() >= deadline:
            return False
        pid = pending.pop()
        if pid in visited:
            continue
        visited.add(pid)
        current = _linux_process(pid)
        if (current is None or current["start_time"] !=
                known[pid]["start_time"]):
            continue
        try:
            tasks = list(Path("/proc", str(pid), "task").iterdir())
        except OSError:
            continue
        for task in tasks:
            try:
                children = (task / "children").read_text().split()
            except FileNotFoundError:
                # CONFIG_CHECKPOINT_RESTORE is optional on maintained Linux.
                _linux_snapshot_descendants(known, deadline)
                return False
            except OSError:
                continue
            for name in children:
                identity = _linux_process(int(name))
                if identity is None or identity["parent"] != pid:
                    continue
                child = identity["pid"]
                if child not in known:
                    known[child] = identity
                if known[child]["start_time"] == identity["start_time"]:
                    pending.append(child)
    return True


def _linux_signal(known, signum):
    # Known descendants remain addressable after entering another session.
    # An incomplete census can omit members of a still-owned leader's group.
    selected = list(known.items())
    if signum != signal.SIGSTOP:
        selected.reverse()
    for pid, identity in selected:
        current = _linux_process(pid)
        if (current is None or current["start_time"] != identity["start_time"]
                or current["state"] == "Z"):
            continue
        try:
            if signum in (signal.SIGSTOP, signal.SIGKILL) and current["group"] == pid:
                # Freeze and withdraw every member of the verified owned group.
                os.killpg(pid, signum)
            else:
                os.kill(pid, signum)
        except ProcessLookupError:
            # A target can disappear after observation. Freeze and withdrawal
            # checks still reobserve the captured process identities.
            pass


def _linux_stopped(known):
    """Require a matching identity to be stopped or no longer executable."""
    for pid, identity in known.items():
        current = _linux_process(pid)
        if (current is not None
                and current["start_time"] == identity["start_time"]
                and current["state"] not in ("T", "t", "Z", "X")):
            return False
    return True


def _linux_freeze(known, budget=5):
    """Stop parents before inspecting children; never run a TERM handler."""
    deadline = time.monotonic() + budget
    _linux_signal(known, signal.SIGSTOP)
    while not _linux_stopped(known) and time.monotonic() < deadline:
        time.sleep(0.001)
    stable = False
    while time.monotonic() < deadline:
        previous = {(pid, identity["start_time"])
                    for pid, identity in known.items()}
        _linux_descendants(known, deadline)
        _linux_signal(known, signal.SIGSTOP)
        while not _linux_stopped(known) and time.monotonic() < deadline:
            time.sleep(0.001)
        current = {(pid, identity["start_time"])
                   for pid, identity in known.items()}
        if (time.monotonic() < deadline and previous == current
                and _linux_stopped(known)):
            stable = True
            break
    for pid, identity in known.items():
        current = _linux_process(pid)
        identity["freeze_state"] = (
            current["state"] if current is not None and
            current["start_time"] == identity["start_time"] else "gone")
        identity["freeze_stable"] = stable
    return stable


def _terminate(process):
    """Withdraw the whole owned process group before returning cancellation."""
    if Path("/proc/self/stat").is_file() and os.name == "posix":
        identity = _linux_process(process.pid)
        known = {} if identity is None else {process.pid: identity}
        if identity is None:
            # An exited leader can leave its still-owned group executable.
            with os.scandir("/proc") as entries:
                for entry in entries:
                    member = (_linux_process(int(entry.name))
                              if entry.name.isdecimal() else None)
                    if member is not None and member["group"] == process.pid:
                        known[member["pid"]] = member
        stable = _linux_freeze(known)
        _linux_signal(known, signal.SIGKILL)
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            # Userspace cannot force uninterruptible kernel work to be reaped.
            # Retain the original failure and publish outstanding identities.
            pass
        deadline = time.monotonic() + 0.5
        while time.monotonic() < deadline:
            remaining = False
            for pid, owned in known.items():
                current = _linux_process(pid)
                if (current is not None and
                        current["start_time"] == owned["start_time"]
                        and current["state"] not in ("Z", "X")):
                    remaining = True
                    break
            if not remaining:
                break
            time.sleep(0.005)
        for pid, owned in known.items():
            current = _linux_process(pid)
            owned["withdrawal_state"] = (
                current["state"] if current is not None and
                current["start_time"] == owned["start_time"] else "gone")
            owned["withdrawal_complete"] = (
                owned["withdrawal_state"] in ("gone", "Z", "X"))
        return list(known.values()), stable
    if os.name == "posix":
        try:
            os.killpg(process.pid, signal.SIGTERM)
        except ProcessLookupError:
            process.wait(timeout=10)
            return [], True
        try:
            process.wait(timeout=0.2)
        except subprocess.TimeoutExpired:
            # Expiry still requires the whole-group withdrawal below.
            pass
        # The parent may exit before its children. Kill the group regardless.
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            # The group may already be gone; still join the parent below.
            pass
    else:
        # CREATE_NEW_PROCESS_GROUP alone does not kill descendant processes.
        subprocess.run(["taskkill", "/PID", str(process.pid), "/T", "/F"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       check=False, timeout=10)
        if process.poll() is None:
            process.kill()
    process.wait(timeout=10)
    return [], True


def _identity(path):
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    return {"path": str(path), "bytes": path.stat().st_size, "sha256": digest}


def _write_json(path, record):
    """Publish complete receipts while preserving the last complete view."""
    temporary = path.with_name(path.name + ".tmp-" + uuid.uuid4().hex)
    try:
        with temporary.open("x") as stream:
            json.dump(record, stream, indent=2)
            stream.write("\n")
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


class _ExecutionRejected(Exception):
    """A completed command violated its caller's explicit execution bounds."""


def _output_bound(outputs, maximum):
    if maximum is not None and sum(os.fstat(stream.fileno()).st_size
                                   for stream in outputs) > maximum:
        raise _ExecutionRejected("command raw log exceeded "
                                 + str(maximum // (1024 * 1024))
                                 + " MiB bound")


def _wait(process, timeout, cancel_event, outputs, maximum):
    """Wait for our exact child; Linux reports its kernel resource accounting.

    wait4 includes descendants only when the child has reaped them. Its maximum
    RSS is the largest process peak, not the sum of a concurrent process tree.
    Global RUSAGE_CHILDREN deltas would mix unrelated concurrent invocations.
    """
    observed = sys.platform.startswith("linux") and hasattr(os, "wait4")
    deadline, delay = time.monotonic() + timeout, 0.001
    while True:
        if cancel_event is not None and cancel_event.is_set():
            raise KeyboardInterrupt
        _output_bound(outputs, maximum)
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise subprocess.TimeoutExpired(process.args, timeout)
        if observed:
            pid, status, usage = os.wait4(process.pid, os.WNOHANG)
            if pid:
                process.returncode = os.waitstatus_to_exitcode(status)
                return process.returncode, {
                    "method": "linux_wait4",
                    "scope": "waited_process_and_reaped_descendants",
                    "user_cpu_seconds": usage.ru_utime,
                    "system_cpu_seconds": usage.ru_stime,
                    "maximum_process_rss_bytes": usage.ru_maxrss * 1024,
                }
            time.sleep(min(delay, remaining))
            delay = min(delay * 2, 0.05)
        else:
            try:
                return process.wait(timeout=min(0.05, remaining)), None
            except subprocess.TimeoutExpired:
                continue


def run(command, *, cwd, env, log=None, timeout=None, stage="command",
        input=None, cancel_event=None, max_output_bytes=None,
        reject_background=False):
    """Execute with cancellation deferred until cleanup and receipts finish."""
    state = {"withdrawing": False}
    previous = {}

    def cancel(signum, frame):
        del signum, frame
        if not state["withdrawing"]:
            state["withdrawing"] = True
            raise KeyboardInterrupt

    if threading.current_thread() is threading.main_thread():
        for signum in (signal.SIGINT, signal.SIGTERM):
            previous[signum] = signal.getsignal(signum)
            signal.signal(signum, cancel)
    try:
        return _run(command, cwd=cwd, env=env, log=log, timeout=timeout,
                    stage=stage, state=state, input=input,
                    cancel_event=cancel_event,
                    max_output_bytes=max_output_bytes,
                    reject_background=reject_background)
    finally:
        for signum, handler in previous.items():
            signal.signal(signum, handler)


def _run(command, *, cwd, env, log, timeout, stage, state, input=None,
         cancel_event=None, max_output_bytes=None, reject_background=False):
    """Return actual results and preserve every failure across later retries.

    A timeout returns 124 after process-tree withdrawal; cancellation returns
    130. Launch errors return 127. Raw stdout/stderr remain in independent
    attempt directories. The conventional log is only a latest-result view.
    """
    command = [os.fspath(item) for item in command]
    if not command or any("\0" in item for item in command):
        raise ValueError("Execution requires a nonempty valid argument vector")
    if max_output_bytes is not None:
        max_output_bytes = positive_integer(max_output_bytes, "output limit")
    if input is not None and not isinstance(input, bytes):
        raise ValueError("Execution input must be bytes")
    from tools.dev.build_lock import child_settings
    env, lock_settings = child_settings(execution_environment(env))
    timeout = command_timeout(env) if timeout is None else float(timeout)
    if not 0 < timeout < float("inf"):
        raise ValueError("Command timeout must be finite and positive")
    temporary = None
    if log is None:
        temporary = tempfile.TemporaryDirectory(prefix="nexus-command-")
        attempt = Path(temporary.name)
    else:
        log = Path(log)
        if log.is_symlink() or any(part.is_symlink() for part in log.parents):
            raise ValueError("Execution log cannot use a symlink path")
        attempt_root = log.parent / (log.stem + ".attempts")
        if attempt_root.is_symlink():
            raise ValueError("Execution attempt root cannot be a symlink")
        attempt = attempt_root / (str(time.time_ns()) + "-" + uuid.uuid4().hex)
        attempt.mkdir(parents=True, exist_ok=False)
    stdout_path, stderr_path = attempt / "stdout.txt", attempt / "stderr.txt"
    stdin_path = attempt / "stdin.bin" if input is not None else None
    if stdin_path is not None:
        stdin_path.write_bytes(input)
    started_ns, started = time.time_ns(), time.monotonic()
    outcome, returncode, process = "completed", 127, None
    resource_usage, failure = None, None
    withdrawn = []
    withdrawal_stable = True
    started_record = {
        "schema": 1, "command": command, "cwd": str(Path(cwd).resolve()),
        "stage": stage, "started_ns": started_ns, "outcome": "running",
        "exit_code": None, "timeout_seconds": timeout,
        "stdout_path": str(stdout_path), "stderr_path": str(stderr_path),
    }
    if stdin_path is not None:
        started_record["stdin"] = _identity(stdin_path)
    # A parent deadline can kill this runner. Retain a truthful started receipt
    # before launching its child; an interrupted attempt cannot look completed.
    _write_json(attempt / "receipt.json", started_record)
    if log is not None:
        receipt_view = log.with_suffix(".command.json")
        if receipt_view.is_symlink():
            raise ValueError("Execution receipt cannot overwrite a symlink")
        _write_json(receipt_view, started_record)
    with stdout_path.open("wb") as stdout, stderr_path.open("wb") as stderr, \
            (stdin_path.open("rb") if stdin_path is not None else
             contextlib.nullcontext(None)) as stdin:
        try:
            if cancel_event is not None and cancel_event.is_set():
                raise KeyboardInterrupt
            settings = ({"start_new_session": True} if os.name == "posix" else
                        {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP})
            settings.update(lock_settings)
            process = subprocess.Popen(command, cwd=cwd, env=env,
                                       stdin=stdin, stdout=stdout,
                                       stderr=stderr, **settings)
            returncode, resource_usage = _wait(
                process, timeout, cancel_event, (stdout, stderr),
                max_output_bytes)
            _output_bound((stdout, stderr), max_output_bytes)
            if reject_background and os.name == "posix":
                try:
                    os.killpg(process.pid, 0)
                except ProcessLookupError:
                    pass
                else:
                    raise _ExecutionRejected("command left background processes")
        except _ExecutionRejected as error:
            returncode, failure, resource_usage = 125, str(error), None
            state["withdrawing"] = True
            withdrawn, withdrawal_stable = _terminate(process)
        except subprocess.TimeoutExpired:
            outcome, returncode = "timed_out", 124
            state["withdrawing"] = True
            withdrawn, withdrawal_stable = _terminate(process)
        except KeyboardInterrupt:
            outcome, returncode = "cancelled", 130
            state["withdrawing"] = True
            if process is not None:
                withdrawn, withdrawal_stable = _terminate(process)
        except OSError as error:
            outcome, returncode = "launch_failed", 127
            stderr.write((str(error) + "\n").encode())
        finally:
            # Further signals cannot interrupt withdrawal or retained receipts.
            # Restore the caller handlers only after _run has retained evidence.
            state["withdrawing"] = True
    record = {
        "schema": 1, "command": command, "cwd": str(Path(cwd).resolve()),
        "stage": stage, "started_ns": started_ns, "finished_ns": time.time_ns(),
        "duration_seconds": time.monotonic() - started,
        "timeout_seconds": timeout, "outcome": outcome,
        "exit_code": returncode,
        "child_returncode": process.returncode if process is not None else None,
        "withdrawn_processes": withdrawn,
        "withdrawal_stable": withdrawal_stable,
        "withdrawal_complete": withdrawal_stable and all(
            item.get("withdrawal_complete", True) for item in withdrawn),
        "build_parallelism": int(env["CMAKE_BUILD_PARALLEL_LEVEL"]),
        "resource_usage": resource_usage,
        "stdout": _identity(stdout_path), "stderr": _identity(stderr_path),
    }
    if failure is not None:
        record["failure"] = failure
    if stdin_path is not None:
        record["stdin"] = _identity(stdin_path)
    _write_json(attempt / "receipt.json", record)
    out = stdout_path.read_text(errors="replace")
    err = stderr_path.read_text(errors="replace")
    if log is not None:
        if log.with_suffix(".command.json").is_symlink():
            raise ValueError("Execution receipt cannot overwrite a symlink")
        log.write_text(out + err)
        record["attempt_receipt"] = str(attempt / "receipt.json")
        _write_json(log.with_suffix(".command.json"), record)
    if temporary is not None:
        temporary.cleanup()
    result = subprocess.CompletedProcess(command, returncode, out, err)
    result.receipt_path = attempt / "receipt.json" if log is not None else None
    result.failure = failure
    return result
