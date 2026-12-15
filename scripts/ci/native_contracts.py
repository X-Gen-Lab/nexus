#!/usr/bin/env python3
"""Execute the full Native runtime plan with case-level Google evidence."""

import argparse
import hashlib
import json
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from scripts.ci.native_build import verify_schedule
from scripts.validation.junit import prepare_report, validate_junit
from tools.dev.presets import binary_directory
from tools.dev import process
from tools.dev.build_lock import build_lock
from tools.dev.native_matrix import SANITIZER_OPTIONS
from tools.evidence.common import digest, load_json, regular_file


SANITIZERS = {"native-asan": ["address", "undefined"], "native-tsan": ["thread"]}


def instrumentation(preset, build):
    """Check actual compiled contexts. Record vendor omissions separately."""
    if preset not in SANITIZERS:
        return None
    expected = SANITIZERS[preset]
    database = regular_file(build / "compile_commands.json").read_bytes()
    objects, external = set(), []
    for entry in json.loads(database):
        source = (Path(entry["directory"]) / entry["file"]).resolve()
        output = entry["output"]
        if not output or output in objects:
            raise ValueError("Missing or duplicate Native object")
        objects.add(output)
        args = entry.get("arguments") or shlex.split(entry["command"])
        flags = [arg for arg in args if arg.startswith(("-fsanitize=", "-fno-sanitize=",
                                                       "-fsanitize-ignorelist", "-fsanitize-blacklist"))]
        if not flags and any(source.is_relative_to(ROOT / name) for name in ("ext", "vendors")):
            external.append(output)
        elif flags != ["-fsanitize=" + ",".join(expected)]:
            raise ValueError("Unexpected sanitizer flags for " + str(source))
    if len(objects) <= len(external):
        raise ValueError("Missing instrumented Native compilation")
    return dict(sanitizers=expected, database_sha256=hashlib.sha256(database).hexdigest(),
                instrumented=len(objects) - len(external), uninstrumented_external=sorted(external),
                options=SANITIZER_OPTIONS)


def check_ctest_settings(plan):
    """Native contracts must exit successfully under the runner's actual settings."""
    protected = set(SANITIZER_OPTIONS) | {"LSAN_OPTIONS"}
    for test in plan["tests"]:
        for prop in test.get("properties", ()):
            name = prop["name"]
            if name in ("WILL_FAIL", "PASS_REGULAR_EXPRESSION") and prop["value"]:
                raise ValueError("CTest cannot override Native exit status: " + test["name"])
            if name in ("ENVIRONMENT", "ENVIRONMENT_MODIFICATION"):
                for setting in prop["value"]:
                    key = setting.partition("=")[0]
                    if key in protected or key.startswith("GTEST_"):
                        raise ValueError("CTest cannot override Native settings: " + key)


def validate_google_report(report, *, not_before_ns=None, expected_cases=None):
    """Require completed GoogleTest cases in addition to valid fresh JUnit."""
    evidence = validate_junit(report, not_before_ns=not_before_ns, google=True)
    if expected_cases is not None and evidence["passed"] != expected_cases:
        raise ValueError("GoogleTest execution differs from discovered cases")
    return evidence


def environment():
    """Clean child test settings without changing the gate's commit index."""
    result = {key: value for key, value in process.development_environment(ROOT).items()
              if not key.startswith("GTEST_")}
    if result.get("SKIP") or result.get("NEXUS_SKIP_TDD"):
        raise ValueError("A hook bypass setting cannot establish TDD evidence")
    if any(name.startswith("GIT_") for name in result):
        local = subprocess.run(["git", "rev-parse", "--local-env-vars"],
                               cwd=ROOT, capture_output=True, text=True,
                               check=True)
        for name in local.stdout.splitlines():
            result.pop(name, None)
    return result


def checked_binary(name, build):
    """Require regular, unaliased executable bytes in the selected build."""
    path = Path(name)
    if (not path.is_file() or
            any(part.is_symlink() for part in (path, *path.parents)) or
            not path.resolve().is_relative_to(Path(build).resolve())):
        raise ValueError("GoogleTest binary is missing, symlink or outside build")
    return path


def execute(command, env, log, *, cancel_event=None):
    """Retain commands and failures for the gate and standalone Native runs."""
    print("+ " + " ".join(map(str, command)), flush=True)
    default_timeout = 60 if log.stem.startswith("discovery-") else 1800
    if log.stem.startswith("execution-"):
        default_timeout = 300
    result = process.run(command, cwd=ROOT, env=env, log=log,
                         stage=log.stem, cancel_event=cancel_event,
                         reject_background=cancel_event is not None,
                         timeout=process.command_timeout(env, default_timeout))
    if result.returncode:
        raise ValueError(f"Command failed ({result.returncode}); see {log}")
    return result.stdout


def discovered_cases(output):
    """Preserve framework identities, including parameter and disabled names."""
    suite = None
    cases = []
    for line in output.splitlines():
        text = line.split("#", 1)[0].rstrip()
        if text and not text[0].isspace() and text.endswith("."):
            suite = text[:-1]
        elif suite is not None and text.startswith("  ") and text.strip():
            cases.append((suite, text.strip()))
    if not cases or len(cases) != len(set(cases)):
        raise ValueError("GoogleTest discovery is empty or contains duplicates")
    return set(cases)


def selected_build(preset):
    """Use the maintained configure preset without accepting CTest filters."""
    build = binary_directory(ROOT, preset)
    if not build.is_relative_to(ROOT.resolve()):
        raise ValueError("Native build directory is outside the checkout")
    return build


def google_binaries(build):
    """Require a nonempty unique executable plan inside this Native build."""
    manifest = load_json(build / "google-contracts.json")
    names = manifest.get("executables")
    if (manifest.get("schema") != 1 or not isinstance(names, list) or not names
            or any(not isinstance(name, str) for name in names)
            or len(names) != len(set(names))):
        raise ValueError("Missing or duplicate GoogleTest executable plan")
    binaries = [checked_binary(name, build) for name in names]
    if (len({binary.name for binary in binaries}) != len(binaries)
            or any(not binary.is_file() or not binary.is_relative_to(build)
                   for binary in binaries)):
        raise ValueError("GoogleTest binary is missing, ambiguous "
                         "or outside build")
    return binaries


def ctest_names(plan, binaries, build):
    """Match the complete CMake executable inventory to CTest commands."""
    tests = plan.get("tests")
    if not isinstance(tests, list) or not tests:
        raise ValueError("CTest plan contains zero tests")
    names = [item.get("name") for item in tests]
    if (any(not isinstance(name, str) or not name for name in names)
            or len(names) != len(set(names))):
        raise ValueError("CTest plan names are missing or duplicated")
    registrations = {}
    standalone = []
    manifest = load_json(build / "google-contracts.json")
    if manifest["executables"] != [str(path) for path in binaries]:
        raise ValueError("Native executable inventory changed during discovery")
    declared = manifest.get("standalone")
    if not isinstance(declared, list) or not declared or not all(isinstance(p, str) for p in declared):
        raise ValueError("Missing standalone Native contract plan")
    expected = {checked_binary(p, build).resolve() for p in declared}
    if len(expected) != len(declared) or expected.intersection(binaries):
        raise ValueError("Ambiguous standalone Native contract plan")
    for item in tests:
        command = item.get("command")
        if (not isinstance(command, list) or not command or not command[0]
                or any(not isinstance(argument, str) for argument in command)):
            raise ValueError("Native runtime command is missing or malformed")
        # Tool interpreters and relocated SDK child builds belong to their
        # complete tool domains, rather than each parent sanitizer profile.
        binary = checked_binary(command[0], build).resolve()
        registrations.setdefault(binary, []).append(command)
        if binary in expected:
            if item["name"] != binary.stem:
                raise ValueError("Standalone Native contract name differs from target")
            standalone.append(dict(name=item["name"], binary=binary.name, arguments=command[1:]))
    for binary in binaries:
        commands = registrations.get(binary.resolve(), [])
        if len(commands) != 1 or commands[0] != [str(binary)]:
            raise ValueError("GoogleTest binary is not registered exactly once "
                             "with an unfiltered CTest command: " + str(binary))
    if (set(registrations) != expected.union(binaries) or
            len(standalone) != len(expected)):
        raise ValueError("Native CTest registrations differ from executable inventory")
    return set(names), standalone


def executable_hashes(plan, build):
    """Bind each runtime command to build-local executable bytes."""
    return {row["name"]: digest(checked_binary(row["command"][0], build))
            for row in plan["tests"]}


def runtime_results(preset, build, env, output, *, run,
                    observe_only=False, report=None):
    """Execute one complete CTest plan and validate every Google case identity."""
    env = env.copy()
    google = output / "google"
    if google.is_symlink():
        raise ValueError("GoogleTest output directory must not "
                         "be a symlink")
    if not observe_only:
        if google.exists():
            shutil.rmtree(google)
        google.mkdir()
    report = report or build / "ctest-results.xml"
    if not observe_only:
        report.unlink(missing_ok=True)
    binaries = google_binaries(build)
    mode = instrumentation(preset, build)
    if mode:
        env.pop("LSAN_OPTIONS", None)
        env.update(mode["options"])
    if not observe_only:
        started_ns = time.time_ns()
        ctest = shutil.which("ctest", path=env["PATH"])
        if not ctest:
            raise ValueError("Missing maintained CTest executable")
        plan = json.loads(run(
            [ctest, "--test-dir", str(build), "--show-only=json-v1"], env,
            output / "ctest-plan.txt"))
        planned, standalone = ctest_names(plan, binaries, build)
        check_ctest_settings(plan)
        hashes = executable_hashes(plan, build)
    discovered = {}
    for index, binary in enumerate(binaries):
        listing = run([str(binary), "--gtest_filter=*", "--gtest_list_tests"],
                      env, output / f"discovery-{index}.txt")
        discovered[binary] = discovered_cases(listing)
    if observe_only:
        print(f"Observed {sum(map(len, discovered.values()))} case names "
              f"using case-list processes; no test cases executed; "
              "qualification=false")
        return None
    # CTest runs the complete runtime plan, including non-Google contracts.
    # GoogleTest's directory output names each report after its executable.
    env.update({"GTEST_OUTPUT": "xml:" + str(google) + "/",
                "GTEST_REPEAT": "1", "GTEST_ALSO_RUN_DISABLED_TESTS": "1"})
    started = prepare_report(report)
    run([ctest, "--preset", preset, "--test-dir", str(build), "--output-on-failure",
             "--no-tests=error", "--parallel", "1", "--output-junit",
             str(report)], env, output / "ctest-execution.txt")
    ctest_result = validate_junit(report, not_before_ns=started)
    executed = {case["name"] for case in ctest_result["cases"]}
    if (ctest_result["skipped"] or executed != planned
            or ctest_result["tests"] != len(planned)):
        raise ValueError("CTest execution differs from its complete plan")
    expected_reports = {binary.name + ".xml" for binary in binaries}
    if {path.name for path in google.iterdir()} != expected_reports:
        raise ValueError("GoogleTest reports differ from "
                         "the executable plan")
    results = []
    for binary in binaries:
        evidence = validate_google_report(
            google / (binary.name + ".xml"), not_before_ns=started,
            expected_cases=len(discovered[binary]))
        identities = {(case["classname"], case["name"])
                      for case in evidence["cases"]}
        if identities != discovered[binary]:
            raise ValueError("GoogleTest execution differs from discovered "
                             "case identities: " + binary.name)
        results.append({"binary": binary.name, **evidence})
    if hashes != executable_hashes(plan, build):
        raise ValueError("Native executable changed during execution")
    return {"passed": sum(result["passed"] for result in results),
            "suites": results, "ctest": ctest_result,
            "executable_sha256": hashes, "runtime_ns": [started_ns, time.time_ns()],
            "standalone": [dict(item, status="passed") for item in standalone],
            **({"instrumentation": mode} if mode else {})}


def execute_native(args, build, *, matrix_output=None):
    """Retain one build lease until all fresh runtime reports are published."""
    output = matrix_output or build / "tdd"
    output.mkdir(parents=True, exist_ok=matrix_output is None)
    summary = output / "execution.json"
    if args.observe_only and summary.exists():
        summary.rename(output / (
            "execution.before-observe-" + uuid.uuid4().hex + ".json"))
    else:
        summary.unlink(missing_ok=True)
    schedule = (verify_schedule(args.preset, build)
                if args.require_build_schedule else None)
    runtime = runtime_results(
        args.preset, build, environment(), output, run=execute,
        observe_only=args.observe_only, report=matrix_output and output / "ctest-results.xml")
    if runtime is None:
        return 0
    summary.write_text(json.dumps({
        "schema": 1, "kind": "development-contract-execution",
        "preset": args.preset, **runtime,
        **({"build_schedule_sha256": schedule} if schedule else {}),
        "scope": "Single complete Native runtime CTest and case-level "
                 "Google execution; mode-independent tools execute in "
                 "separate complete domains, not inferred here; "
                 "not historical TDD order or physical qualification",
    }, indent=2) + "\n")
    print(f"Executed {runtime['ctest']['passed']} CTest entries and "
          f"{runtime['passed']} GoogleTest cases once; "
          f"evidence: {summary}")
    return 0


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--preset", required=True, choices=(
        "native-debug", "native-release", "native-asan", "native-tsan"))
    parser.add_argument("--matrix-run", nargs=2, type=Path, metavar=("BUILD", "OUTPUT"),
                        help="require the matrix's leased build and a fresh report directory")
    parser.add_argument("--require-build-schedule", action="store_true",
                        help="Check this preset's fresh Native shard receipts before running")
    parser.add_argument("--observe-only", action="store_true", help=(
        "Execute unfiltered case-list processes only; do not run test cases "
        "or produce execution qualification"))
    args = parser.parse_args(arguments)
    try:
        build = selected_build(args.preset)
        output = None
        if args.matrix_run:
            leased, output = args.matrix_run
            if (build != leased or args.observe_only or not output.is_absolute()
                    or any(part.is_symlink() for part in (output, *output.parents))):
                raise ValueError("Invalid matrix build or report directory")
        with build_lock(build):
            return execute_native(args, build, matrix_output=output)
    except (OSError, ValueError, KeyError, TypeError, IndexError, subprocess.SubprocessError) as error:
        print(f"Native CI execution rejected: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
