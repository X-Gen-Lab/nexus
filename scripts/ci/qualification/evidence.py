"""Match reviewed responsibilities to original reports and complete process transcripts."""

from pathlib import Path
import shutil
import subprocess

from scripts.ci import verification_reports as validate
from scripts.ci.qualification.receipts import check_chunk, require
from tools.dev.process import development_environment
from tools.evidence.common import digest, file_identity, load_json, verify_file_identity
from tools.evidence.identity import canonical_digest


PROFILES = ("developer", "fast", "pr", "integration", "release", "hardware")
TOOL_DOMAINS = {
    "tools": ("ci", "configure", "testing"),
    "integration": ("integration", "freertos"),
}
POLICY = {
    "version": 1,
    "selection": "shadow",
    "automatic_waivers": False,
    "claims": {
        "O01": dict(owner="toolchain", risk="critical", failure="unusable consumer",
                    criterion="build relocated consumers and execute host workloads"),
        "O02": dict(owner="configuration", risk="critical", failure="incorrect binding",
                    criterion="check configuration, capabilities, routing and rejection"),
        "O03": dict(owner="runtime", risk="critical", failure="lifecycle or recovery",
                    criterion="execute behavior, concurrency and fault contracts in every mode"),
        "O04": dict(owner="platform", risk="critical", failure="invalid target or budget",
                    criterion="link each declared workload and enforce its resource limits"),
        "O05": dict(owner="QA", risk="critical", failure="undetected regression",
                    criterion="reconcile discovery, inputs, executions and outputs"),
        "O06": dict(owner="documentation", risk="high", failure="unsupported public claim",
                    criterion="verify both languages, supported examples and vendor profiles"),
    },
}


def contract(row):
    name = row["id"]
    if "cases" in row:
        return dict(runner="assembly", claims=["O01", "O02", "O04"])
    if name in ("native-debug", "native-release", "native-asan", "native-tsan"):
        return dict(runner="ctest", claims=["O03", "O05"])
    claims = {
        "style": ["O05"], "docs": ["O06"], "tools": ["O02", "O05"],
        "integration": ["O01", "O02", "O04", "O05"],
        "sdk": ["O01", "O04"], "tidy": ["O03", "O05"], "cppcheck": ["O03", "O05"],
        "arch": ["O04"], "threadx": ["O04"], "os-security": ["O03", "O04"],
        "esp-hosted": ["O02", "O04", "O06"], "arm-empty": ["O02", "O04"],
    }
    if name not in claims:
        raise ValueError("unknown verification runner " + name)
    return dict(runner=name, claims=claims[name])


CRC_SOURCE = "components/algorithms/src/crc.c"
CRC_ASSEMBLY = "cmake/package/verification/common_components/f407.toml"
CRC_TARGET = "nexus_algorithms_crc"


def crc_compiler(root):
    env = development_environment(root)
    compiler = shutil.which("arm-none-eabi-gcc", path=env["PATH"])
    require(compiler and not any(env.get(k) for k in (
        "CFLAGS", "CXXFLAGS", "ASMFLAGS", "LDFLAGS", "CPATH", "C_INCLUDE_PATH",
        "CPLUS_INCLUDE_PATH", "GCC_EXEC_PREFIX", "COMPILER_PATH", "LIBRARY_PATH",
        "CMAKE_PREFIX_PATH", "CMAKE_PROGRAM_PATH", "CMAKE_TOOLCHAIN_FILE")),
        "unknown compiler or environment override")
    return digest(Path(compiler).resolve())


def check_crc(root, record):
    """Require the current CRC translation unit, even when the linker discards it."""
    graph = record["graph"]
    path = str(root / CRC_SOURCE)
    units = [u for u in graph["compilations"] if u["source"] == path]
    compiler = record["profile"]["languages"]["C"]["compiler"]
    require(len(units) == 1 and units[0]["target"] == CRC_TARGET and graph["files"][path] == digest(path) and
            compiler["sha256"] == crc_compiler(root),
            "CRC implementation missing or stale in selected ARM firmware")
    folder = root / "build/affected-arm" / Path(CRC_ASSEMBLY).with_suffix("")
    obj = verify_file_identity(units[0]["object"])
    require(obj.resolve().is_relative_to(folder.resolve()), "CRC object outside the selected build")


def check_links(root, source, report, *, selected=None):
    """Derive the inventory from Git and bind the fast consumer to its compiled CRC input."""
    from tools.measurement.artifacts import previous_link, read_manifest
    from tools.testing.arm_links import linked_image
    from tools.testing.build_impact import frozen_assemblies

    tree, inventory = frozen_assemblies(root, source["checkout"])
    if selected is not None:
        require(selected == [CRC_ASSEMBLY] and CRC_ASSEMBLY in inventory,
                "unreviewed ARM selection")
        inventory = selected
    if (not inventory or tree != source["tree"] or report["tree"] != tree
            or report["assemblies"] != sorted(inventory)
            or len(report["links"]) != len(inventory)):
        raise ValueError("incomplete ARM link inventory")
    for name, image in zip(sorted(inventory), report["links"], strict=True):
        directory = root / "build/affected-arm" / Path(name).with_suffix("")
        link = linked_image(directory / "bin", assembly=root / name)
        prefix = directory / "bin/nexus_firmware"
        path = prefix.with_suffix(".manifest.json")
        record = read_manifest(path)
        previous_link(path, record)
        if selected is not None:
            check_crc(root, record)
        artifacts = {key: file_identity(prefix.with_suffix(suffix)) for key, suffix in (
            ("elf", ".elf"), ("binary", ".bin"), ("map", ".map"), ("resources", ".resources.json"))}
        if (record["assembly"] != file_identity(root / name) or record["artifacts"] != artifacts
                or image != {"assembly": name, "manifest_sha256": digest(path), **link}):
            raise ValueError("wrong ARM image or resource evidence for " + name)


def read_reports(build, row, source, *, root=Path(__file__).resolve().parents[3], window=None):
    reports = {}
    name = row["id"]
    native_schedule = package = None
    for relative in row["reports"]:
        path = build / relative
        report = load_json(path, max_bytes=64 << 20)
        if relative == "assembly-results/observed.json":
            from scripts.ci.assembly_evidence import validate_images

            archive = build / "assembly-evidence.tgz"
            bundle = report.get("archive", {})
            require(report.get("schema") == 1 and report.get("source") == source["checkout"]
                    and report.get("chunk") == name and report.get("assembly") == row["assembly"]
                    and isinstance(report.get("images"), dict) and bundle.get("count", 0) > 0
                    and archive.is_file() and bundle.get("bytes") == archive.stat().st_size
                    and bundle.get("sha256") == digest(archive), "wrong archive for " + name)
            validate_images(row["cases"], report["images"], root=root)
        elif name == "arm-empty":
            check_links(root, source, report, selected=row.get("assemblies"))
        elif "cases" in row:
            check_chunk(row, report, source)
        elif relative.endswith("/execution.json"):
            native_schedule = validate.check_native(
                path.parent, name, report, require_schedule=row.get("profile") != "developer")
        else:
            require(report.get("status") == "passed", "unsuccessful report " + relative)
            if relative.endswith(("schedule.json", "build-schedule.json")):
                from scripts.ci.scheduling import validate_schedule
                validate_schedule(report)
                if name in ("tidy", "cppcheck"):
                    from scripts.ci.quality_tools import validate_execution
                    validate_execution(root, report, path.parent, window=window)
                if name.startswith("native-"):
                    require(report["plan_sha256"] == native_schedule, "build/test schedule mismatch")
                require(report.get("preset" if name.startswith("native-") else "kind") == name,
                        "wrong schedule identity")
            elif name == "esp-hosted":
                validate.check_hosted(root, source, path, report)
            elif name == "style":
                validate.check_style(root, report)
                if "base_ref" in row:
                    require(report.get("base_ref") == row["base_ref"], "wrong style baseline")
            elif name in TOOL_DOMAINS or relative.endswith("docs-tests.json"):
                validate.check_suite(relative, report)
            elif name == "sdk" and "robot/" in relative:
                wheel, = (build / "wheels").glob("*.whl")
                validate.check_robot(path.parent, source, report, package, wheel, window=window)
            elif name == "sdk":
                package = validate.check_sdk(path.parent, source, report, window=window)
            elif name == "docs":
                validate.check_documentation(source, report, path.parent, window=window)
            else:
                validate.check_arm(relative, report, directory=path.parent)
        reports[relative] = digest(path)
    return reports


def report_root(root, output, row):
    if "cases" in row:
        return output / ("assemblies-" + row["id"])
    if row["id"] == "arm-empty":
        return output / "arm-empty"
    return root / "build"


def _check(condition, message):
    if not condition:
        raise ValueError(message)


def _command_history(root, folder, row, actual, commands, plan_sha):
    from scripts.ci.verification_reports import command_receipt

    paths = set(folder.glob("*.attempts/*/receipt.json"))
    _check(commands and len(actual["commands"]) == len(commands), "incomplete command list")
    end = actual["started_ns"]
    for index, (argv, recorded) in enumerate(zip(commands, actual["commands"], strict=True)):
        attempts = folder / f"{index}.attempts"
        candidates = list(attempts.glob("*/receipt.json"))
        if not candidates:
            raise FileNotFoundError("missing command receipt " + str(attempts))
        _check(len(candidates) == 1, "duplicate command attempt")
        path, = candidates
        paths.remove(path)
        receipt = load_json(path)
        stage = f"verification/{plan_sha}/{row['id']}/{index}"
        _check(digest(path) == recorded and command_receipt(path, stage) == argv
               and receipt["cwd"] == str(root) and type(receipt["exit_code"]) is int
               and type(receipt["child_returncode"]) is int
               and all(receipt[key]["path"] == str(path.with_name(key + ".txt"))
                       for key in ("stdout", "stderr"))
               and end <= receipt["started_ns"] <= receipt["finished_ns"] <= actual["finished_ns"],
               "wrong execution identity, time or transcript")
        end = receipt["finished_ns"]
    _check(not paths, "unexpected command receipts")
    return receipt["started_ns"], receipt["finished_ns"]


def _inspect(root, output, plan, execution, missing, failures):
    from scripts.ci import verification_commands

    expected = {row["id"]: row for row in plan["obligations"]}
    _check(len(expected) == len(plan["obligations"]), "duplicate planned obligation")
    _check(execution["kind"] == "verification-execution" and type(execution["schema"]) is int
           and execution["schema"] == 1
           and execution["plan"] == canonical_digest(plan)
           and canonical_digest(execution["source"]) == canonical_digest(plan["source"]),
           "different source or plan")
    jobs, workers = execution["jobs"], execution["workers"]
    _check(type(jobs) is int and type(workers) is int and 0 < workers <= jobs,
           "invalid resource allocation")
    rows = {r["id"]: r for r in execution["results"]}
    _check(len(rows) == len(execution["results"]) and rows.keys() <= expected.keys(),
           "unexpected or duplicate execution")
    _check((output / "plan.json").stat().st_mtime_ns <= execution["started_ns"]
           and {p.name for p in (output / "logs").iterdir()} <= expected.keys(),
           "late plan or unplanned attempts")
    if not expected:
        missing.append("no software obligations")
    for name, row in expected.items():
        actual = rows.get(name)
        if not actual or actual.get("status") in ("pending", "blocked", "not_run", "running"):
            if actual and actual.get("exit_code") not in (None, 0, 124, 127, 130):
                failures.append(name + ": concealed command failure")
            else:
                missing.append(name + ": " + actual["diagnostic"] if actual and
                               actual.get("diagnostic") else name)
            continue
        if actual["status"] != "pass":
            failures.append(name + ": " + actual.get("diagnostic", str(actual["status"])))
            continue
        try:
            _check(type(actual["exit_code"]) is int and actual["exit_code"] == 0
                   and execution["started_ns"] <= actual["started_ns"]
                   <= actual["finished_ns"] <= execution.get("finished_ns", actual["finished_ns"]),
                   "bad command exit or time")
            for dependency in set(row["prerequisites"]) - {"changes"}:
                _check(rows.get(dependency, {}).get("status") == "pass"
                       and rows[dependency]["finished_ns"] <= actual["started_ns"],
                       "prerequisite incomplete")
            commands = verification_commands.commands(root, output, row, jobs // workers)
            last_start, last_end = _command_history(
                root, output / "logs" / name, row, actual, commands, execution["plan"])
            directory = report_root(root, output, row)
            if row.get("runner") == "ctest":
                runtime = load_json(directory / row["reports"][0], max_bytes=64 << 20)
                start, end = runtime["runtime_ns"]
                _check(last_start <= start <= end <= last_end, "Native runtime outside command window")
            for relative in row["reports"]:
                modified = (directory / relative).stat().st_mtime_ns
                _check(actual["started_ns"] <= modified <= actual["finished_ns"],
                       "report outside execution window")
            checked = read_reports(directory, row, plan["source"], root=root,
                                   window=(actual["started_ns"], actual["finished_ns"]))
            _check(checked == actual["reports"], "changed reports")
            if "cases" in row:
                from scripts.ci.assembly_evidence import validate_commands
                validate_commands(row["cases"], directory / "assembly-results", root)
        except FileNotFoundError as error:
            missing.append(f"{name}: {error}")
        except (OSError, KeyError, ValueError, TypeError, IndexError, AttributeError,
                subprocess.SubprocessError) as error:
            failures.append(f"{name}: {error}")
    if "finished_ns" not in execution:
        missing.append("execution unfinished")


def evaluate(root, output, plan):
    """Require a trusted, independently regenerated plan. A local pass has limited scope."""
    missing, failures = [], []
    path = output / "execution.json"
    if not path.is_file():
        missing.append("missing execution.json")
    else:
        try:
            _inspect(root, output, plan, load_json(path), missing, failures)
        except (KeyError, ValueError, TypeError, IndexError, AttributeError, OSError) as error:
            failures.append(str(error))
    profile = plan["profile"]
    if profile == "hardware":
        missing.append("requires separately qualified hardware observations")
    if profile == "release":
        missing.extend(["independent cold reproduction", "independent release review"])
    if plan["source"]["dirty"] and profile != "developer":
        missing.append("dirty checkout")
    verdict = "FAIL" if failures else "BLOCKED" if missing else "PASS"
    feedback = (dict(feedback_only=True, selection=plan["impact"]["mode"])
                if profile == "fast" else {})
    return dict(schema=1, kind="verification-decision", source=plan["source"], **feedback,
                profile=profile, plan=canonical_digest(plan), verdict=verdict,
                obligations=len(plan["obligations"]),
                claims=sorted({c for row in plan["obligations"] for c in row["claims"]}),
                failures=failures, blocked=missing, physical_status="not_executed",
                not_applicable=plan["not_applicable"])
