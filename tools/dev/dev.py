#!/usr/bin/env python3
"""One thin entry point that preserves native CMake/CTest command exit codes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import uuid

if __name__ == "__main__":
    sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.dev import process, provenance
from tools.dev.build_lock import build_lock
from tools.dev.presets import Presets


class ExecutionResult(int):
    """Keep integer exit semantics while carrying this invocation's receipt."""

    def __new__(cls, returncode, receipt_path):
        result = super().__new__(cls, returncode)
        result.receipt_path = receipt_path
        return result


def executable(name):
    local = ROOT / ".venv" / ("Scripts" if os.name == "nt" else "bin") / name
    found = str(local) if local.is_file() else shutil.which(name)
    if not found:
        raise ValueError(f"Missing {name}: install "
                         "dependencies/environment-tools.txt")
    return found


def execute(command, environment, *, cancel_event=None, workspace=None):
    """Retain isolated output; publish one atomic latest-result navigation."""
    print("+ " + " ".join(command), flush=True)
    quality = (workspace or ROOT / "build") / "quality"
    directory = (quality / "developer-commands" /
                 (str(time.time_ns()) + "-" + uuid.uuid4().hex))
    log = directory / "command.txt"
    result = process.run(command, cwd=ROOT, env=environment,
                         log=log, stage="development",
                         cancel_event=cancel_event)
    # The public JSON is the only latest-result authority. Both its log and
    # receipt refer to immutable invocation paths, so parallel completions
    # cannot combine one command's output with another command's identity.
    record = json.loads(result.receipt_path.read_text())
    with log.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    record.update({"attempt_receipt": str(result.receipt_path),
                   "log": {"path": str(log), "bytes": log.stat().st_size,
                           "sha256": digest}})
    provenance.atomic_json(
        quality / "developer-command.command.json", record)
    print(result.stdout, end="")
    print(result.stderr, end="", file=sys.stderr)
    print("Command log: " + str(log), flush=True)
    return ExecutionResult(result.returncode, result.receipt_path)



def workspace_identity():
    """A manifest triggers complete verification, never a check bypass."""
    manifest = ROOT / ".nexus-source-sdk.json"
    if manifest.exists() or manifest.is_symlink():
        # Normal CMake/CTest commands do not depend on SDK packaging. Load the
        # owned verifier only when this scope claims an installed SDK identity.
        try:
            sys.path.insert(0, str(ROOT / "cmake/package"))
            import package_source_sdk as source_sdk
            return source_sdk.verify(ROOT)
        except (ImportError, OSError, ValueError, TypeError, KeyError) as error:
            message = "Invalid source SDK identity: " + str(error)
            raise ValueError(message) from error
    if not (ROOT / ".git").exists():
        raise ValueError("Use a development checkout or verified source SDK")
    return None


def require_checkout(action):
    """Reject repository-only commands before loading unavailable SDK modules."""
    manifest = ROOT / ".nexus-source-sdk.json"
    if manifest.exists() or manifest.is_symlink():
        workspace_identity()
    elif (ROOT / ".git").exists():
        return
    raise ValueError(action + " requires a development checkout with "
                     "repository tests and governance materials")


def capture_provenance(action, preset, environment, native, receipt, command,
                       *, build=None):
    """Bind successful native commands to observed bytes, never qualification."""
    try:
        if receipt is None:
            raise ValueError("Actual invocation receipt is missing")
        if build is None:
            selection = argparse.Namespace(action=action, preset=preset)
            build = command_build(selection, native, Presets(ROOT, environment))
        provenance.capture(ROOT, build, receipt, action=action,
                           expected_command=command, expected_cwd=ROOT)
    except (OSError, ValueError, KeyError, TypeError) as error:
        destination = ROOT / "build/quality/developer-provenance-failures"
        destination.mkdir(parents=True, exist_ok=True)
        failure = destination / (str(time.time_ns()) + "-" + uuid.uuid4().hex
                                 + ".json")
        provenance.atomic_json(failure, {
            "schema": 1, "status": "capture_failed", "action": action,
            "preset": preset, "command_receipt": str(receipt),
            "error": str(error), "qualification": False,
        })
        raise ValueError("Build provenance failed; retained "
                         + str(failure)) from error


def doctor(environment, native):
    """Diagnose explicit target requirements; tools-only remains available."""
    parser = argparse.ArgumentParser(prog="dev.py doctor")
    parser.add_argument("--target",
                        choices=("tools", "native", "arm", "contracts",
                                 "docs", "workflows"),
                        default="tools")
    args, remaining = parser.parse_known_args(native)
    if args.target in ("workflows", "docs"):
        require_checkout("doctor --target " + args.target)
    if args.target == "workflows":
        return execute([sys.executable, "scripts/ci/lint_workflows.py",
                        "--doctor"] + remaining, environment)
    if args.target == "docs":
        return execute([sys.executable, "tools/documentation/cli.py", "doctor"]
                       + remaining, environment)
    if remaining:
        raise ValueError("Unknown doctor arguments: " + " ".join(remaining))
    if args.target == "contracts":
        from tools.configure import authored
        schema = ROOT / "tools/configure/assembly.schema.json"
        if json.loads(schema.read_text()) != authored.editor_schema():
            raise ValueError("Assembly editor schema is stale; regenerate "
                             "tools/configure/assembly.schema.json from "
                             "tools.configure.authored.editor_schema()")
    identity = workspace_identity()
    lock_path = ROOT / "dependencies/environment.lock.json"
    lock = json.loads(lock_path.read_text())
    minimum = tuple(int(part) for part in lock["python"]["minimum"].split("."))
    if sys.version_info[:len(minimum)] < minimum:
        raise ValueError("Python differs from the locked minimum "
                         + lock["python"]["minimum"])
    try:
        import tomllib
    except ImportError as error:
        raise ValueError("Python must provide stdlib tomllib") from error
    tomllib.loads("schema = 2")
    version = ".".join(map(str, sys.version_info[:3]))
    print(f"Python: {version} ({sys.executable}); stdlib tomllib available")
    for name in ("cmake", "ninja"):
        result = subprocess.run([executable(name), "--version"],
                                capture_output=True, text=True, check=True,
                                timeout=30)
        expected = lock["tools"][name]
        observed = re.search(r"\d+(?:\.\d+)+", result.stdout.splitlines()[0])
        if observed is None or observed.group() != expected:
            raise ValueError(f"{name} differs from locked {expected}")
        print(result.stdout.splitlines()[0])
    required = {
        "tools": (), "native": ("gcc", "g++"),
        "arm": ("arm-none-eabi-gcc",),
        "contracts": ("gcc", "g++", "arm-none-eabi-gcc"),
    }[args.target]
    for name in ("gcc", "g++", "arm-none-eabi-gcc"):
        compiler = shutil.which(name, path=environment["PATH"])
        if not compiler:
            if name in required:
                raise ValueError(f"Missing {name} required for {args.target}")
            print(f"{name}: unavailable; its target cannot be configured")
            continue
        result = subprocess.run([compiler, "-dumpfullversion"],
                                capture_output=True, text=True, check=True,
                                timeout=30)
        actual = result.stdout.strip()
        expected = lock["arm_compiler" if name.startswith("arm-") else
                        "native_compiler"]["version"]
        if name in required and actual != expected:
            raise ValueError(f"{name} differs from locked {expected}: {actual}")
        print(f"{name}: {actual} ({compiler})")
    if identity is not None:
        print("Verified source SDK: " + identity["source_revision"])
        print("Tool diagnosis only: repository review/documentation "
              "governance materials are not packaged")
        return 0
    return 0


def command_build(args, native, presets):
    """Resolve native directory overrides before acquiring their build lease."""
    kind = "configure" if args.action == "check" else args.action
    selected = presets.selected(kind, args.preset)
    if kind != "configure":
        selected = presets.selected("configure", selected["configurePreset"])
    build = Path(selected["binaryDir"])
    if args.action not in ("configure", "test"):
        return build
    options = ("-B", "-S") if args.action == "configure" else ("--test-dir",)
    for index, argument in enumerate(native):
        for option in options:
            if argument == option:
                if index + 1 >= len(native):
                    raise ValueError(option + " requires a directory")
                value = native[index + 1]
            elif argument.startswith(option + "="):
                value = argument[len(option) + 1:]
            elif len(option) == 2 and argument.startswith(option):
                value = argument[2:]
            else:
                continue
            if not value:
                raise ValueError(option + " requires a directory")
            directory = ROOT / value
            if option == "-S":
                if directory.resolve() != ROOT.resolve():
                    raise ValueError("dev configure requires its own source "
                                     "checkout; use CMake for external projects")
            else:
                build = directory
    return build if build.is_absolute() else ROOT / build


def managed_action(args, native, environment, build, selected_test=None):
    """Run one action while the caller retains its complete build lease."""
    if args.action == "check":
        result = execute([sys.executable, "scripts/ci/style_gate.py",
                          "--all", "--report",
                          "build/quality/style-gate.json"], environment)
        if result:
            return result
        return execute([sys.executable, "scripts/ci/tdd_gate.py", "--all",
                        "--preset", args.preset], environment)
    tool = "ctest" if args.action == "test" else "cmake"
    command = [executable(tool)]
    if args.action == "build":
        command += ["--build"]
    external = getattr(args, "external_build", None)
    destination = {"workspace": build} if external else {}
    if external:
        if args.action == "test":
            command.append("--test-dir")
        command.append(str(build))
    else:
        command += ["--preset", args.preset]
    if args.action == "test":
        command += ["--output-on-failure", "--no-tests=error"]
    if args.action == "test":
        report = build / "ctest-results.xml"
        sys.path.insert(0, str(ROOT))
        from scripts.validation.junit import prepare_report, validate_junit
        started = prepare_report(report)
        result = execute(command + ["--output-junit", str(report)] + native,
                         environment, **destination)
        if result:
            return result
        evidence = validate_junit(report, not_before_ns=started)
        filters = ("-R", "-E", "-I", "-L", "-LE", "--tests-regex",
                   "--exclude-regex", "--tests-information",
                   "--label-regex",
                   "--label-exclude", "--rerun-failed", "--tests-from-file",
                   "--exclude-from-file")
        focused = bool(selected_test.get("filter")) or any(
            arg.split("=", 1)[0] in filters
            or any(arg.startswith(prefix) and arg != prefix
                   for prefix in ("-R", "-E", "-I", "-L"))
            for arg in native)
        google_selection = {
            key: environment[key] for key in
            ("GTEST_FILTER", "GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX")
            if key in environment
        }
        focused |= bool(google_selection)
        scope = "focused-development" if focused else (
            "external-development" if external else "preset-development")
        report.with_suffix(".execution.json").write_text(json.dumps({
            "schema": 1, "kind": scope, "preset": args.preset,
            "native_arguments": native, "junit": str(report),
            "google_selection": google_selection,
            "execution": evidence, "qualification": False,
        }, indent=2) + "\n")
        print(f"Validated fresh {scope} execution: "
              f"{evidence['passed']} test cases; full contract "
              "qualification "
              "uses check")
        return 0
    result = execute(command + native, environment, **destination)
    if result == 0 and args.record_provenance:
        capture_provenance(args.action, args.preset, environment, native,
                           getattr(result, "receipt_path", None),
                           command + native, build=build)
    return result


def external_action(args, native, environment):
    """Reuse the managed lease, timeout, logs and JUnit checks outside the SDK."""
    if (args.action not in {"build", "test"} or args.preset or args.record_provenance or
            (native and not (args.action == "build" and len(native) == 2 and
                             native[0] == "--target" and not native[1].startswith("-")))):
        raise ValueError("External SDK builds accept only build [--target name] or test")
    from tools.evidence.common import load_json, regular_file
    from tools.evidence.identity import verify_input_root

    build = args.external_build.resolve(strict=True)
    prefix = ROOT.parents[2]
    if not build.is_dir() or build.is_relative_to(prefix) or not workspace_identity():
        raise ValueError("Expected a configured consumer outside the installed SDK")
    with build_lock(build):
        cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
        for name, expected in (("Nexus_DIR", prefix / "lib/cmake/Nexus"),
                               ("CMAKE_CACHEFILE_DIR", build)):
            values = re.findall(rf"^{name}:[^=\n]+=(.+)$", cache, re.MULTILINE)
            if len(values) != 1 or Path(values[0]).resolve(strict=True) != expected:
                raise ValueError("Consumer cache differs from the selected " + name)
        owner = load_json(regular_file(build / ".nexus-build-owner.json"))
        if owner.get("source_root") != str(ROOT):
            raise ValueError("Consumer build tree belongs to a different SDK")
        result = managed_action(args, native, environment, build, {})
        if result == 0 and args.action == "build":
            for _, image in provenance.selected_firmware(build, native[1:]):
                verify_input_root(image["configuration_inputs"], ROOT)
        return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("configure", "build", "test",
                                          "check", "doctor", "prepare",
                                          "cache", "docs",
                                          "create", "flash", "debug", "monitor",
                                          "timings", "support",
                                          "matrix"))
    parser.add_argument("--preset")
    parser.add_argument("--external-build", type=Path)
    parser.add_argument("--record-provenance", action="store_true",
                        help="record verified configure/build identity for "
                             "device operations or delivery")
    args, native = parser.parse_known_args(argv)
    try:
        if args.record_provenance and args.action not in ("configure", "build"):
            raise ValueError("--record-provenance requires configure or build")
        if args.action in ("matrix", "docs", "check"):
            require_checkout(args.action)
        if args.action == "matrix":
            if args.preset is not None:
                raise ValueError("matrix selects --presets, not --preset")
            from tools.dev import native_matrix
            return native_matrix.main(native)
        if args.action == "support":
            if args.preset is not None:
                raise ValueError("support requires an exact --assembly; --preset is not evidence")
            from tools.maintenance import capabilities
            return capabilities.main(native, support_command=True)
        environment = process.execution_environment(os.environ)
        if args.external_build:
            return external_action(args, native, environment)
        # Prefer the pinned local tools without requiring shell activation.
        local_bin = ROOT / ".venv" / ("Scripts" if os.name == "nt" else "bin")
        environment["PATH"] = (str(local_bin) + os.pathsep
                               + environment.get("PATH", ""))
        if args.action == "create":
            from tools.dev import projects
            return projects.main(native)
        if args.action in ("flash", "debug", "monitor"):
            from tools.dev import device
            return device.main(args.action, native)
        if args.action == "timings":
            from tools.dev import timings
            return timings.main(native)
        if args.action == "docs":
            return execute([sys.executable, "tools/documentation/cli.py"] + native,
                           environment)
        if args.action == "doctor":
            return doctor(environment, native)
        if args.action in ("prepare", "cache"):
            modules = {"prepare": "dependencies", "cache": "cache"}
            command = [sys.executable,
                       "tools/dev/" + modules[args.action] + ".py"]
            if args.action == "prepare":
                command.append("prepare")
                selection = argparse.ArgumentParser(add_help=False)
                selection.add_argument("--scope")
                selected, _ = selection.parse_known_args(native)
                if selected.scope in (None, "preset"):
                    command += ["--preset", args.preset or "native-debug"]
                    if selected.scope is None:
                        command += ["--scope", "preset"]
                elif args.preset is not None:
                    raise ValueError("--preset requires --scope preset")
            return execute(command + native, environment)
        if args.action == "check":
            if native:
                raise ValueError("check accepts no native CMake arguments")
        args.preset = args.preset or "native-debug"
        presets = Presets(ROOT, environment)
        build = command_build(args, native, presets)
        selected_test = (presets.selected("test", args.preset)
                         if args.action == "test" else None)
        with build_lock(build):
            return managed_action(args, native, environment, build, selected_test)
    except (OSError, ValueError, subprocess.CalledProcessError,
            subprocess.TimeoutExpired) as error:
        print(f"Nexus developer command rejected: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
