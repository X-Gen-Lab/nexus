#!/usr/bin/env python3
"""Exercise two independent products with a relocated, read-only Source SDK."""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shlex
import shutil
import sys
import tarfile
import venv

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.dev import process  # noqa: E402
from tools.evidence.common import (  # noqa: E402
    atomic_json, digest, file_identity, git_observation_environment, load_json, regular_file,
)
from tools.measurement.artifacts import read_manifest  # noqa: E402

PRODUCT = ROOT / "tests/integration/robot"
MODELS = {"native": "NATIVE_MODEL", "f407": "STM32F407ZGT6", "gd32f470": "GD32F470ZGT6"}
COMMANDS = {"power": ("12", "5"), "chassis": ("5", "12")}
OBSERVATIONS = [
    "rejected admitted serviced settled",
    "start-failure settled recovered",
    "timeout drain quarantine recovered re-admitted",
    "stop closing cancelled joined",
]
HOST_IMPORT_CHECK = ("import importlib.util as u; "
                     "assert all(u.find_spec(n) is None for n in ('tools', 'scripts'))")


def consumer_environment():
    env = git_observation_environment()
    for name in ("PYTHONPATH", "PYTHONHOME", "VIRTUAL_ENV", "CPATH", "C_INCLUDE_PATH",
                 "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH", "LIBRARY_PATH", "CMAKE_INCLUDE_PATH",
                 "CMAKE_LIBRARY_PATH", "CMAKE_PREFIX_PATH", "CMAKE_TOOLCHAIN_FILE",
                 "Nexus_ROOT", "Nexus_DIR", "CFLAGS", "CXXFLAGS", "ASFLAGS", "LDFLAGS"):
        env.pop(name, None)
    env.update(PIP_NO_INDEX="1", PIP_DISABLE_PIP_VERSION_CHECK="1",
               PYTHONNOUSERSITE="1", PYTHONDONTWRITEBYTECODE="1", NEXUS_BUILD_JOBS="1")
    return env


def workspace(path):
    """A failed or completed run can never be used as the next invocation."""
    path.mkdir(parents=True)
    return path.resolve(strict=True)


def unpack_sdk(archive, destination):
    """Accept only regular files under one canonical package directory."""
    destination.mkdir()
    root = None
    with tarfile.open(archive, "r:gz") as stream:
        for entry in stream:
            name = PurePosixPath(entry.name)
            if (not entry.isfile() or len(name.parts) < 2 or name.is_absolute() or
                    name.as_posix() != entry.name or "\\" in entry.name or
                    ":" in entry.name or ".." in name.parts or
                    not name.parts[0].startswith("nexus-source-sdk-") or
                    (root and root != name.parts[0])):
                raise ValueError("Unexpected SDK archive member: " + entry.name)
            root = name.parts[0]
            path = destination.joinpath(*name.parts)
            try:
                path.parent.mkdir(parents=True, exist_ok=True)
                with path.open("xb") as output, stream.extractfile(entry) as source:
                    shutil.copyfileobj(source, output)
            except OSError as exc:
                raise ValueError("Conflicting SDK archive member: " + entry.name) from exc
    if not root:
        raise ValueError("Empty SDK archive")
    return destination / root


class Commands:
    """Preserve raw attempts even when the node cannot finish building."""

    def __init__(self, evidence, name, record):
        self.path = evidence / name
        self.path.mkdir()
        self.record = record
        self.records = record.setdefault("commands", [])

    def run(self, args, cwd):
        log = self.path / f"command-{len(self.records):02}.log"
        result = process.run(args, cwd=cwd, env=consumer_environment(), log=log,
                             stage="external-robot", reject_background=True)
        receipt = json.loads(result.receipt_path.read_bytes())
        self.records.append({
            "receipt": result.receipt_path.relative_to(self.path.parent).as_posix(),
            "sha256": file_identity(result.receipt_path)["sha256"],
            "exit_code": result.returncode,
        })
        if (result.returncode or receipt["child_returncode"] != 0 or
                receipt["outcome"] != "completed" or not receipt["withdrawal_complete"]):
            raise ValueError(f"{log.name} failed, exit {result.returncode}")
        return result.stdout


def run_nodes(root, evidence, names, workers, build):
    """Join every submitted node. A sibling's failure cannot erase its receipts."""
    def execute(name):
        result = {"name": name, "status": "failed", "physical_status": "not_executed"}
        commands = Commands(evidence, name, result)
        try:
            directory = workspace(root / name)
            result.update(build(name, directory, commands))
            result["status"] = "passed"
        except (OSError, ValueError, KeyError, RuntimeError) as exc:
            result["error"] = str(exc)
        atomic_json(commands.path / "result.json", result)
        return result

    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as pool:
        return list(pool.map(execute, names))


def check_closure(graph, sdk=None):
    """Inspect actual image edges, compilation units and linker inputs."""
    paths = [item["source"] for item in graph["compilations"]]
    paths.extend(item["path"] for item in graph["link_inputs"])
    if sdk is not None:
        # An external checkout's ancestors cannot select a peripheral.
        workspace_root = Path(sdk).parents[3]
        paths = [p.relative_to(workspace_root).as_posix() if p.is_relative_to(workspace_root)
                 else p.name for p in map(Path, paths)]
    for value in (*graph["targets"], *paths):
        if re.search(r"(^|[/_.-])(usb|dwc|lwip|network|ethernet|lvgl|graphics)([/_.-]|$)",
                     value.lower()):
            raise ValueError("Robot image retained an unselected dependency: " + value)


def gpio_delta(baseline, selected):
    """Changing the peripheral set must retain UART and only add GPIO work."""
    def units(graph):
        return {(target, path) for target, paths in graph.items() for path in paths}

    uart = units(baseline)
    combined = units(selected)
    added = combined - uart
    if (not uart < combined or "nexus_io_gpio" in baseline or
            "nexus_io_gpio" not in selected or any(
                target != "nexus_io_gpio" and "/gpio/" not in path
                for target, path in added)):
        raise ValueError("GPIO changed an unrelated SDK compilation")
    return sorted([target, path] for target, path in added)


def application_includes(row, build, source, sdk):
    allowed = [build / "nexus/generated", source]
    allowed.extend(sdk / name for name in (
        "io/include", "arch/include", "core/include", "os/include", "os/native/include",
        "soc/stm32/stm32f4/include"))
    if Path(row["file"]).name == "scenario.c":
        allowed.append(sdk / "tests/support/native/include")
    for token in shlex.split(row["command"]):
        if token.startswith("-I") and token[2:] not in {str(p) for p in allowed}:
            raise ValueError("Unexpected application include: " + token)
    return allowed


def check_headers(log, build, source, sdk, expected):
    """Check each product translation unit's real command and Ninja header facts."""
    entries = json.loads((build / "compile_commands.json").read_bytes())
    rows = [row for row in entries if Path(row["file"]).parent == source]
    if sorted(Path(row["file"]).name for row in rows) != sorted(expected):
        raise ValueError("Product compile set differs from the requested node")
    atomic_json(log.path / "application-commands.json", rows)
    for row in rows:
        allowed = application_includes(row, build, source, sdk)
        data = log.run(["ninja", "-C", build, "-t", "deps", row["output"]], source)
        header, *inputs = data.strip().splitlines()
        if "(VALID)" not in header or not inputs:
            raise ValueError("Missing compiler dependency record")
        for line in inputs:
            path = (build / line.strip()).resolve(strict=True)
            if (path.is_relative_to(sdk) or path.is_relative_to(ROOT)) and not any(
                    path.is_relative_to(p) for p in allowed):
                raise ValueError("Private product dependency: " + str(path))


def install(directory, archive, wheel, revision, log):
    """Install the wheel in an isolated interpreter. No index or SDK fixture."""
    env = directory / "host"
    venv.EnvBuilder(with_pip=False).create(env)
    binary = env / ("Scripts" if os.name == "nt" else "bin")
    python = binary / ("python.exe" if os.name == "nt" else "python")
    nx = binary / ("nx.exe" if os.name == "nt" else "nx")
    empty = workspace(directory / "empty")
    log.run([sys.executable, "-I", "-B", "-m", "pip", "--python", python, "install",
             "--no-index", "--no-cache-dir", "--no-deps", wheel], empty)
    log.run([python, "-I", "-c", HOST_IMPORT_CHECK], empty)
    prefix = unpack_sdk(archive, directory / "export").rename(directory / "relocated SDK")
    if (prefix / "share/nexus/src/tests/integration/robot").exists():
        raise ValueError("External product must not ship inside the SDK")
    for path in [*prefix.rglob("*"), prefix]:
        path.chmod(0o555 if path.is_dir() else 0o444)
    options = ["--sdk-prefix", prefix, "--expected-revision", revision]
    summary = json.loads(log.run([nx, "sdk", "verify", *options], empty))
    sdk = prefix / "share/nexus/src"
    identity = json.loads((sdk / ".nexus-source-sdk.json").read_bytes())
    if (not identity["publishable"] or identity["source_dirty"] or
            identity["source_revision"] != revision or not identity["profile"]["host_support"] or
            summary["snapshot_sha256"] != identity["snapshot_sha256"]):
        raise ValueError("Unexpected SDK source or profile")
    return nx, prefix, identity


def product_inputs(role, board):
    """One source selection for the actual build and its offline evidence."""
    control = role == "uart_only"
    units = ["uart_only.c"] if control else [
        "node.c", role + ".c", "scenario.c" if board == "native" else "run.c"]
    files = {name: (PRODUCT / name).read_bytes() for name in
             ["CMakeLists.txt", *units, *([] if control else ["node.h"])]}
    document = (PRODUCT / (board + ".toml")).read_text(encoding="utf-8")
    if control:
        document = document.split("[gpio.status]", 1)[0]
    return units, {**files, "assembly.toml": document.encode()}


def configure_command(role, board, directory, prefix, revision):
    source = directory / "source"
    build = directory / "build"
    sdk = prefix / "share/nexus/src"
    assembly = source / "assembly.toml"
    args = ["cmake", "-S", source, "-B", build, "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=Release", f"-DNexus_DIR={prefix / 'lib/cmake/Nexus'}",
            "-DNEXUS_BUILD_TESTS=OFF", "-DNEXUS_BUILD_WORKLOAD=OFF",
            f"-DNEXUS_ASSEMBLY_FILE={assembly}", f"-DNEXUS_EXPECTED_SOURCE_REVISION={revision}",
            f"-DROBOT_NODE={role}"]
    args.append("-DNEXUS_TEST_SUPPORT=ON" if board == "native" else
                f"-DCMAKE_TOOLCHAIN_FILE={sdk / 'cmake/toolchains/arm-gcc.cmake'}")
    return list(map(str, args))


def resolved_node(config, role, board, inputs):
    kinds = {"uart"} if role == "uart_only" else {"uart", "gpio"}
    if (config["part"] != MODELS[board] or config["components"] or config["physical_qualified"]
            or {row["kind"] for row in config["controllers"]} != kinds
            or not any(x["path"].endswith("/assembly.toml") and
                       x["sha256"] == inputs["assembly.toml"] for x in config["inputs"])):
        raise ValueError("Resolved board, assembly or selected controllers differ")
    return {"part": config["part"], "board": config["board"],
            "configuration_sha256": config["configuration_sha256"],
            "image_sha256": config["image_sha256"], "runtime_executed": board == "native"}


def image_scope(graph, sdk, role):
    check_closure(graph, sdk)
    if ("nexus_io_uart" not in graph["targets"] or
            ("nexus_io_gpio" in graph["targets"]) == (role == "uart_only")):
        raise ValueError("UART-only and GPIO targets differ from the application")
    selected = {}
    for unit in graph["compilations"]:
        path = PurePosixPath(unit["source"])
        if path.is_relative_to(sdk):
            target = unit["target"]
            if target == role + "_nexus_startup":
                target = "startup"
            selected.setdefault(target, []).append(path.relative_to(sdk).as_posix())
    return {"targets": sorted(graph["targets"]), "sdk_units": selected}


def verify_node(name, directory, log, nx, prefix, revision):
    role, board = name.split("-", 1)
    sdk = prefix / "share/nexus/src"
    source = workspace(directory / "source")
    build = directory / "build"
    units, files = product_inputs(role, board)
    for filename, data in files.items():
        (source / filename).write_bytes(data)
    assembly = source / "assembly.toml"
    inputs = {p.name: digest(p) for p in source.iterdir()}
    log.record["inputs"] = inputs
    log.run(["git", "init", "--quiet", source], directory)
    log.run(configure_command(role, board, directory, prefix, revision), directory)
    options = ["--sdk-prefix", prefix, "--expected-revision", revision]
    try:
        log.run([nx, "build", *options, "--build-dir", build, "--target", role], directory)
    finally:
        nested = build / "quality/developer-commands"
        if nested.is_dir():
            shutil.copytree(nested, log.path / "developer-commands")
    check_headers(log, build, source, sdk, units)
    path = build / "nexus/generated/resolved.json"
    config = json.loads(path.read_bytes())
    result = resolved_node(config, role, board, inputs)
    shutil.copyfile(path, log.path / "resolved.json")
    if board == "native":
        executable = build / "bin" / role
        log.record["executable"] = file_identity(executable)
        shutil.copyfile(executable, log.path / executable.name)
        argv = [str(executable), *COMMANDS[role]]
        observation = log.run(argv, directory).splitlines()
        check_native(role, executable, argv, observation)
        if file_identity(executable) != log.record["executable"]:
            raise ValueError("Native fault observations or binary identity differ")
        result["observations"] = observation
    else:
        manifest = build / "bin" / (role + ".manifest.json")
        image = json.loads(log.run([nx, "inspect", "artifact", *options,
                                    "--manifest", manifest], directory))
        if (image != json.loads(manifest.read_bytes()) or image["target"] != role or
                image["resolved"] != file_identity(path) or
                image["assembly"] != file_identity(assembly) or
                image["image_sha256"] != config["image_sha256"]):
            raise ValueError("Inspected image differs from the selected build")
        result.update(image_scope(image["graph"], sdk, role))
        result["artifacts"] = image["artifacts"]
        result["manifest"] = file_identity(manifest)
        shutil.copyfile(manifest, log.path / manifest.name)
        for info in image["artifacts"].values():
            output = Path(info["path"])
            shutil.copyfile(output, log.path / output.name)
    if any(file_identity(source / filename)["sha256"] != value for filename, value in inputs.items()):
        raise ValueError("Node input changed during execution")
    return result


def node_names():
    """Canonical role, board and UART-only controls in result order."""
    names = [f"{role}-{board}" for board in MODELS for role in COMMANDS]
    names.extend(f"uart_only-{board}" for board in MODELS if board != "native")
    return names


def gpio_changes(nodes):
    changes = {}
    for control in nodes:
        if control["name"].startswith("uart_only-"):
            for node in nodes:
                if node["part"] == control["part"] and node is not control:
                    changes[node["name"]] = gpio_delta(control["sdk_units"], node["sdk_units"])
    return changes


def check_file(path, identity, label):
    """Read only the retained copy. The original absolute path is a label."""
    actual = file_identity(path)
    if (identity["path"] != str(label) or PurePosixPath(label).name != path.name or
            any(identity[k] != actual[k] for k in ("size", "sha256"))):
        raise ValueError("Different retained file: " + path.name)


def check_native(role, executable, command, lines):
    if command != [str(executable), *COMMANDS[role]] or lines != OBSERVATIONS:
        raise ValueError("Unexpected Native observation or invocation")


def recorded_commands(root, item):
    """Pair declared commands with retained stdout, never a path outside this node."""
    records = []
    for index, ref in enumerate(item["commands"]):
        path, = (root / f"command-{index:02}.attempts").glob("*/receipt.json")
        if (ref["receipt"] != path.relative_to(root.parent).as_posix() or
                ref["sha256"] != digest(path)):
            raise ValueError("Mismatched command receipt")
        record = load_json(path)
        records.append((record["command"], regular_file(
            path.with_name("stdout.txt"), nonempty=False).read_bytes()))
    return records


def check_product_commands(root, source, build, sdk, units, records):
    path = regular_file(root / "application-commands.json")
    rows = json.loads(path.read_bytes())
    if sorted(row["file"] for row in rows) != sorted(str(source / name) for name in units):
        raise ValueError("Unexpected application units")
    for row, (argv, stdout) in zip(rows, records, strict=True):
        application_includes(row, build, source, sdk)
        obj = row["output"]
        lines = stdout.decode().splitlines()
        if (row["directory"] != str(build) or
                shlex.split(row["command"])[-4:] != ["-o", obj, "-c", row["file"]] or
                argv != ["ninja", "-C", str(build), "-t", "deps", obj] or
                not lines or not lines[0].startswith(obj + ":") or "(VALID)" not in lines[0] or
                row["file"] not in {line.strip() for line in lines[1:]}):
            raise ValueError("Unexpected application compilation or Ninja observation")
    return rows


def check_firmware(root, node, build, sdk, role, rows, options, command):
    label = build / "bin" / (role + ".manifest.json")
    path = root / label.name
    check_file(path, node["manifest"], label)
    manifest = read_manifest(path)
    argv, output = command
    if (argv != [options[0], "inspect", "artifact", *options[1:], "--manifest", str(label)] or
            json.loads(output) != manifest or manifest["target"] != role or
            manifest["assembly"]["sha256"] != node["inputs"]["assembly.toml"] or
            manifest["assembly"]["path"] != str(build.parent / "source/assembly.toml") or
            any(manifest[key] != node[key] for key in ("artifacts", "image_sha256", "configuration_sha256"))):
        raise ValueError("Different inspected firmware")
    check_file(root / "resolved.json", manifest["resolved"], build / "nexus/generated/resolved.json")
    for key, suffix in (("binary", ".bin"), ("elf", ".elf"), ("map", ".map"),
                        ("resources", ".resources.json")):
        filename = role + suffix
        check_file(root / filename, manifest["artifacts"][key], build / "bin" / filename)
    graph = manifest["graph"]
    if any(node[key] != value for key, value in image_scope(graph, sdk, role).items()):
        raise ValueError("Different linked SDK units")
    for row in rows:
        unit, = (u for u in graph["compilations"] if u["source"] == row["file"])
        # Ninja adds depfile tracking to the CMake compilation entry.
        obj = row["output"]
        args = shlex.split(row["command"])
        actual = shlex.split(unit["command"])
        tracking = ["-MD", "-MT", obj, "-MF", obj + ".d"]
        if actual not in (args, [*args[:-4], *tracking, *args[-4:]]):
            raise ValueError("Different application compiler invocation")
        if (unit["target"] != role or unit["object"]["path"] != str(build / row["output"]) or
                graph["files"][row["file"]] != node["inputs"][PurePosixPath(row["file"]).name]):
            raise ValueError("Different application object or source")


def verify_evidence(directory, report, wheel):
    """Reconcile the relocated product evidence with its SDK worker and wheel."""
    check_file(wheel, report["wheel"], report["wheel"]["path"])
    pip, isolated, before, after = recorded_commands(directory / "workspace", report)
    python = PurePosixPath(isolated[0][0])
    historical = python.parents[2]
    nx = str(python.with_name("nx"))
    prefix = historical / "relocated SDK"
    revision = report["source_revision"]
    options = ["--sdk-prefix", str(prefix), "--expected-revision", revision]
    if (pip[0][1:] != ["-I", "-B", "-m", "pip", "--python", str(python), "install",
                       "--no-index", "--no-cache-dir", "--no-deps", report["wheel"]["path"]] or
            isolated[0][1:] != ["-I", "-c", HOST_IMPORT_CHECK] or
            before != after or before[0] != [nx, "sdk", "verify", *options] or
            json.loads(before[1])["snapshot_sha256"] != report["snapshot_sha256"]):
        raise ValueError("Different host installation or SDK observation")
    for name, node in zip(node_names(), report["nodes"], strict=True):
        role, board = name.split("-", 1)
        root = directory / name
        work = historical / name
        source, build = work / "source", work / "build"
        units, files = product_inputs(role, board)
        expected = {key: hashlib.sha256(data).hexdigest() for key, data in files.items()}
        resolved = resolved_node(load_json(root / "resolved.json"), role, board, expected)
        records = recorded_commands(root, node)
        if (node["name"] != name or node["inputs"] != expected or
                any(node[key] != value for key, value in resolved.items()) or
                records[0][0] != ["git", "init", "--quiet", str(source)] or
                records[1][0] != configure_command(role, board, work, prefix, revision) or
                records[2][0] != [nx, "build", *options, "--build-dir", str(build), "--target", role]):
            raise ValueError("Different product or build: " + name)
        nested, = (root / "developer-commands").rglob("receipt.json")
        argv = load_json(nested)["command"]
        if argv[1:] != ["--build", str(build), "--target", role] or Path(argv[0]).name != "cmake":
            raise ValueError("Different nested build")
        sdk = prefix / "share/nexus/src"
        rows = check_product_commands(root, source, build, sdk, units, records[3:-1])
        if board == "native":
            executable = build / "bin" / role
            check_file(root / role, node["executable"], executable)
            argv, output = records[-1]
            check_native(role, executable, argv, output.decode().splitlines())
            if node["observations"] != OBSERVATIONS:
                raise ValueError("Unexpected Native observations")
        else:
            check_firmware(root, node, build, sdk, role, rows, [nx, *options], records[-1])
    if report["added_gpio_units"] != gpio_changes(report["nodes"]):
        raise ValueError("Unexpected GPIO comparison")


def verify_products(args, directory, evidence, report):
    log = Commands(evidence, "workspace", report)
    report.update(wheel=file_identity(args.wheel), sdk=file_identity(args.sdk_archive))
    revision = args.expected_revision
    nx, prefix, identity = install(directory, args.sdk_archive, args.wheel, revision, log)
    report.update(source_tree=identity["source_tree"], snapshot_sha256=identity["snapshot_sha256"])

    def build(name, path, commands):
        return verify_node(name, path, commands, nx, prefix, revision)

    names = node_names()
    nodes = run_nodes(directory, evidence, names, args.workers, build)
    report["nodes"] = nodes
    log.run([nx, "sdk", "verify", "--sdk-prefix", prefix,
             "--expected-revision", revision], directory / "empty")
    if report["wheel"] != file_identity(args.wheel) or report["sdk"] != file_identity(args.sdk_archive):
        raise ValueError("Wheel or source archive changed during validation")
    if any(node["status"] != "passed" for node in nodes):
        raise ValueError("At least one robot consumer failed")
    report["added_gpio_units"] = gpio_changes(nodes)
    for role in COMMANDS:
        group = [n["inputs"] for n in nodes if n["name"].startswith(role + "-")]
        for unit in ("node.c", "node.h", role + ".c"):
            if {row[unit] for row in group} != {file_identity(PRODUCT / unit)["sha256"]}:
                raise ValueError("Business code differs across boards: " + unit)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--sdk-archive", required=True, type=Path)
    parser.add_argument("--wheel", required=True, type=Path)
    parser.add_argument("--expected-revision", required=True)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--workers", type=int, choices=(1, 2, 3), default=2)
    args = parser.parse_args(argv)
    args.sdk_archive = args.sdk_archive.absolute()
    args.wheel = args.wheel.absolute()
    directory = workspace(args.output)
    evidence = workspace(directory / "evidence")
    report = {"schema_version": 1, "scope": "external-robot", "status": "failed",
              "physical_status": "not_executed", "source_revision": args.expected_revision,
              "workers": args.workers, "nodes": []}
    try:
        verify_products(args, directory, evidence, report)
        report["status"] = "passed"
    except (OSError, KeyError, RuntimeError, ValueError, tarfile.TarError) as exc:
        report["error"] = str(exc)
    finally:
        atomic_json(evidence / "verification.json", report)
    print(f"Robot consumers: {report['status']} ({evidence})")
    return int(report["status"] != "passed")


if __name__ == "__main__":
    raise SystemExit(main())
