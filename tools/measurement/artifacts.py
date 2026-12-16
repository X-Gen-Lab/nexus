"""Publish the selected image's actual build inputs after its ELF audit."""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shlex
import shutil
import sys
import tempfile

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.evidence.common import (
    EvidenceError, atomic_json, digest, fields, file_identity, load_json, run_adapter,
    sha256_value, verify_file_identity,
)
from tools.evidence.identity import canonical_digest, resolved_input_files, verify_input_root
from tools.measurement import resources
from tools.measurement.build_profile import attributes, verify_abi_options
from tools.measurement.build_resources import check_generator


class UnchangedOverrun(EvidenceError):
    """The checked image still matches the link and exceeds its new budget."""


def target_graph(build, name):
    """Only follow the named consumer. Other configured targets need not exist on disk."""
    replies = build / ".cmake/api/v1/reply"
    index = load_json(max(replies.glob("index-*.json")))
    path = index["reply"]["codemodel-v2"]["jsonFile"]
    model = load_json(replies / path, max_bytes=64 << 20)
    config, = model["configurations"]
    records = {entry["id"]: entry for entry in config["targets"]}
    root, = [key for key, value in records.items() if value["name"] == name]
    pending = [root]
    targets, languages = {}, {}
    while pending:
        key = pending.pop()
        entry = records[key]
        target = entry["name"]
        if target in targets:
            continue
        data = load_json(replies / entry["jsonFile"], max_bytes=64 << 20)
        dependencies = [item["id"] for item in data.get("dependencies", [])]
        targets[target] = {
            "type": data["type"],
            # CMake enumerates dependency edges in no guaranteed order.
            # Preserve multiplicity. Ninja records the actual link order.
            "dependencies": sorted(records[dep]["name"] for dep in dependencies),
            "artifacts": [item["path"] for item in data.get("artifacts", [])],
        }
        pending.extend(dependencies)
        for source in data.get("sources", []):
            if "compileGroupIndex" in source:
                group = data["compileGroups"][source["compileGroupIndex"]]
                path = (Path(model["paths"]["source"]) / source["path"]).resolve()
                languages[target, path] = group["language"]
    return targets, languages


def batches(paths):
    """Bound both adapter argument count and the command length on Windows."""
    batch, size = [], 0
    for path in paths:
        if len(batch) >= 96 or size + len(path) > 24000:
            yield batch
            batch, size = [], 0
        batch.append(path)
        size += len(path) + 3
    if batch:
        yield batch


def ninja_records(build, ninja, target):
    """Intersect the target plan with Ninja's completed objects and VALID dependencies."""
    def read(*args):
        return run_adapter([ninja, *args], 30, cwd=build, output_limit=64 << 20).decode()

    plan = json.loads(read("-t", "compdb-targets", "-x", target))
    records = {}
    for line in (build / ".ninja_log").read_text().splitlines():
        fields = line.split("\t")
        if len(fields) == 5:
            records[fields[3]] = {"command_hash": fields[4], "elapsed_ms": int(fields[1]) - int(fields[0])}
    objects = (entry["output"] for entry in plan if entry["output"].endswith((".o", ".obj")))
    dependencies = {}
    # The Ninja deps tool repairs a partial trailing entry by truncating its
    # input. Never permit it to touch the live log of a parallel sibling link.
    with tempfile.TemporaryDirectory(dir=build / "CMakeFiles") as temporary:
        scratch = Path(temporary)
        shutil.copyfile(build / ".ninja_deps", scratch / ".ninja_deps")
        rules = scratch / "inspect.ninja"
        rules.write_text("builddir = " + scratch.relative_to(build).as_posix() + "\n")
        for group in batches(objects):
            text = read("-f", str(rules), "-t", "deps", *group)
            for block in text.replace("\r\n", "\n").strip().split("\n\n"):
                header, *paths = block.splitlines()
                match = re.fullmatch(r"(.+): #deps (\d+), deps mtime \d+ \(VALID\)", header)
                if match and int(match[2]) == len(paths):
                    dependencies[match[1]] = [line.removeprefix("    ") for line in paths]
    return plan, records, dependencies


def inspect_abi(objects, readelf):
    """Assembly can omit enum/FP tags. LTO objects can defer attributes until link."""
    result = {}
    for paths in batches(objects):
        result.update(zip(paths, attributes(readelf, paths), strict=True))
    return result


def compilation(entry, language, profile, tags, deps):
    # Ninja prints native Windows separators in the compiler path. CMake
    # records forward slashes. Keep the original command in the receipt.
    command = entry["command"]
    argv = shlex.split(command.replace("\\", "/") if sys.platform == "win32" else command)
    expected = profile["languages"][language]
    if expected["argv"][0] not in argv:
        raise EvidenceError("Object driver differs from the probed language")
    verify_abi_options(argv, profile["cpu"]["compile_options"])
    if tags is not None:
        probe = expected["attributes"]
        required = language != "ASM" and not any(arg.startswith("-flto") for arg in argv)
        for key in ("Tag_CPU_arch", "Tag_ABI_enum_size", "Tag_ABI_VFP_args"):
            if (required or key in tags) and tags.get(key) != probe.get(key):
                raise EvidenceError(f"Object ABI differs from the probe for {key}")
    source = (Path(entry["directory"]) / entry["file"]).resolve()
    inputs = [str((Path(entry["directory"]) / path).resolve()) for path in deps]
    if language != "ASM" and str(source) not in inputs:
        raise EvidenceError("Compiled source missing from dependency log")
    return {"language": language, "source": str(source), "directory": entry["directory"],
            "command": entry["command"], "inputs": list(dict.fromkeys([str(source), *inputs]))}


def reference_allowed(command, image, resolved):
    """Only the selected ELF's CMake finalizer can enable a test provider."""
    for stage in command.split(" && "):
        # Windows cmd wrappers quote multiple stages, including directory changes.
        if "FinalizeFirmware.cmake" not in stage:
            continue
        argv = shlex.split(stage)
        if len(argv) < 3 or argv[-2] != "-P" or Path(argv[-1]).name != "FinalizeFirmware.cmake":
            continue
        checker, = [arg.removeprefix("-Dcommand=").split(";")
                    for arg in argv if arg.startswith("-Dcommand=")]
        policy = ["--elf", image.as_posix(), "--resolved", resolved.as_posix(), "--require-cpu",
                  "--budget", (resolved.parent / "resource-budget.json").as_posix(),
                  "--report", image.with_suffix(".resources.json").as_posix(), "--allow-reference"]
        return checker[-len(policy):] == policy
    return False


def budget_stamp(args):
    return args.image.parent.parent / "CMakeFiles" / (args.target + ".budget-inputs")


def image_graph(args, profile):
    build = args.build
    targets, languages = target_graph(build, args.target)
    plan, records, dependencies = ninja_records(build, args.ninja, args.target)
    entries = {item["output"]: item for item in plan if item["output"].endswith((".o", ".obj"))}
    database = {Path(item["directory"]) / item["output"]: item
                for item in json.loads((build / "compile_commands.json").read_text())}
    outputs = [str(build / item) for item in entries]
    arm = profile["cpu"]["arch"] != "native"
    tags = inspect_abi(outputs, args.readelf) if arm else {}
    contexts, files = [], {}
    policy = canonical_digest(profile)
    for obj, entry in entries.items():
        match = re.search(r"(?:^|/)CMakeFiles/([^/]+)\.dir/", obj)
        if not match or obj not in records or obj not in dependencies:
            raise EvidenceError(f"Missing object build or VALID dependencies for {obj}")
        target = match[1]
        source = (build / entry["file"]).resolve()
        language = languages[target, source]
        if build / obj in database:
            declared = database[build / obj]
            if (Path(declared["directory"]) / declared["file"]).resolve() != source:
                raise EvidenceError(f"Compilation database differs for {obj}")
        elif target in (args.target, args.target + "_nexus_startup"):
            raise EvidenceError(f"Missing compile command for {obj}")
        unit = compilation(entry, language, profile, tags.get(str(build / obj)), dependencies[obj])
        for path in unit["inputs"]:
            if path not in files:
                files[path] = digest(path)
        context = canonical_digest({"profile": policy, "unit": unit,
                                    "inputs": [files[p] for p in unit["inputs"]]})
        contexts.append({**unit, "target": target, "context_sha256": context,
                         "object": file_identity(build / obj), "ninja": records[obj],
                         "attributes": tags.get(str(build / obj))})
    if not contexts:
        raise EvidenceError("Target has no compiled objects")
    graph = {"targets": targets, "compilations": contexts, "files": files}
    if arm:
        if {args.target, args.target + "_nexus_startup"} - {x["target"] for x in contexts}:
            raise EvidenceError("Missing application or startup compilation")
    consumer = targets[args.target]
    if consumer["type"] == "EXECUTABLE":
        output = (build / consumer["artifacts"][0]).resolve()
        edge, = [entry for entry in plan if (build / entry["output"]).resolve() == output]
        link, = [stage for stage in edge["command"].split(" && ") if " -o " in stage]
        if arm and output != args.image:
            raise EvidenceError("Image path differs from the generated target")
        if not arm and (not output.is_file() or edge["output"] not in records):
            raise EvidenceError("No completed Native link for this target")
        verify_abi_options(shlex.split(link), profile["cpu"]["compile_options"])
        if arm:
            graph["allow_reference"] = reference_allowed(edge["command"], output, args.resolved)
            # Include archive and application PRE_LINK stages, not just the
            # driver fragment. Keep the independent budget rule out of the key.
            stamp = budget_stamp(args)
            rules = sorted((row["output"], row["command"]) for row in plan
                           if build / row["output"] != stamp)
            graph["rule_commands_sha256"] = canonical_digest({"rules": rules})
        graph["link_command"] = link
    return graph


def checked_profile(args, resolved=None):
    expected = (args.build / "CMakeFiles/nexus-profile.sha256").read_text()
    if digest(args.profile) != expected:
        raise EvidenceError("Build profile changed since configuration")
    profile = load_json(args.profile)
    if resolved is None:
        if profile["cpu"]["arch"] != "native":
            raise EvidenceError("Expected a Native build")
    elif profile["cpu"] != resolved["cpu_profile"] or profile["backend"] != "nexus-platform":
        raise EvidenceError("Different platform CPU or build backend")
    verify_toolchain(profile)
    return profile


def verify_toolchain(profile):
    chain = profile["toolchain"]
    for item in (chain["lock"], *chain["tools"].values(), *chain["runtime"].values()):
        verify_file_identity(item)
    for language in profile["languages"].values():
        verify_file_identity(language["compiler"])
        verify_file_identity(language["object"])


def read_manifest(path):
    record = load_json(path, max_bytes=64 << 20)
    expected = record.pop("manifest_sha256")
    if (record["schema_version"] != 1 or record["kind"] != "artifact_manifest" or
            record["physical_status"] != "not_executed" or
            path.name != record["target"] + ".manifest.json" or
            canonical_digest(record) != expected):
        raise EvidenceError("Invalid firmware manifest or target identity")
    # Legacy graphs remain readable for comparison. Live verification always
    # rebuilds the entire graph including the command digest.
    graph = record["graph"]
    fields(graph, {"targets", "compilations", "files", "allow_reference",
                   "link_command", "link_inputs"}, {"rule_commands_sha256"})
    if "rule_commands_sha256" in graph:
        sha256_value(graph["rule_commands_sha256"])
    record["manifest_sha256"] = expected
    return record


def link_receipt(path):
    target = path.name.removesuffix(".manifest.json")
    return path.parent.parent / "CMakeFiles" / (target + ".nexus-link.json")


def link_identity(record):
    """Only facts invariant under a budget-only recheck belong to the link."""
    facts = {key: record[key] for key in (
        "target", "platform", "linked_configuration_sha256", "image_sha256", "layout",
        "profile_file", "generator", "generator_paths")}
    facts["resolved_path"] = record["resolved"]["path"]
    # Duration belongs in the full manifest, never in the link key. Keep
    # each observed Ninja command hash and all ordered compile/link inputs.
    graph = record["graph"]
    units = []
    for unit in graph["compilations"]:
        ninja = dict(unit["ninja"])
        ninja.pop("elapsed_ms")
        units.append({**unit, "ninja": ninja})
    facts["graph_sha256"] = canonical_digest({**graph, "compilations": units})
    facts["artifacts"] = {key: record["artifacts"][key] for key in ("elf", "binary", "map")}
    return facts


def previous_link(path, record):
    receipt = load_json(link_receipt(path))
    if receipt != link_identity(record):
        raise EvidenceError("Image graph or identity differs from the completed link")
    return receipt


def require_closed_link(args, graph):
    """A pre-compile overrun cannot rule out a pending application generator."""
    def read(*command):
        return run_adapter([args.ninja, "-t", *command], 30,
                           cwd=args.build, output_limit=64 << 20).decode()

    def inputs(target):
        paths = read("inputs", "-0", "-E", target).split("\0")
        return {args.build / path for path in paths if path}

    # Only the selected objects, static libraries, link and this budget
    # rule are covered. A generator's previous output can still be current
    # on disk while Ninja has queued its replacement.
    stamp = budget_stamp(args)
    known = {args.image, stamp}
    known.update(Path(unit["object"]["path"]) for unit in graph["compilations"])
    known.update(args.build / path for target in graph["targets"].values()
                 if target["type"] == "STATIC_LIBRARY" for path in target["artifacts"])
    plan = json.loads(read("compdb-targets", args.target))
    # The compilation database may omit custom commands without inputs.
    if (any(args.build / row["output"] not in known for row in plan) or
            sorted(read("commands", args.target).splitlines()) !=
            sorted(row["command"] for row in plan)):
        raise EvidenceError("Additional build rules require a fresh link")
    # Also cover prerequisites with no producer, such as prebuilt objects
    # and application LINK_DEPENDS. Only subtract this checker's own inputs.
    known.update(Path(path) for path in graph["files"])
    known.update((args.build, args.resolved.parent / "memory.ld",
                  Path(__file__).resolve().parents[2] / "cmake/platform/FinalizeFirmware.cmake"))
    selected = inputs(args.target) - inputs(stamp.relative_to(args.build).as_posix())
    if not selected or not selected.issubset(known):
        raise EvidenceError("Additional build inputs require a fresh link")


def local_tool(name):
    tool = shutil.which(name)
    if not tool:
        raise EvidenceError(f"Verification requires {name} on PATH")
    return str(Path(tool).absolute())


def verify_manifest(path: Path) -> dict:
    """Replay the current target graph with local tools, never commands from a receipt."""
    try:
        path = Path(path).absolute()
        record = read_manifest(path)
        receipt = previous_link(path, record)
        target = path.name.removesuffix(".manifest.json")
        prefix = path.with_name(target)
        build = next(root for root in path.parents
                     if (root / "CMakeFiles/nexus-images.txt").is_file())
        registry = (build / "CMakeFiles/nexus-images.txt").read_text().splitlines()
        if prefix.as_posix() not in registry:
            raise EvidenceError("Image is not registered by this CMake project")
        args = argparse.Namespace(build=build, target=target, image=path.with_name(target + ".elf"),
                                  platform=receipt["platform"], profile=Path(receipt["profile_file"]["path"]),
                                  resolved=Path(receipt["resolved_path"]), ninja=local_tool("ninja"),
                                  readelf=local_tool("arm-none-eabi-readelf"))
        actual = measure(args, receipt["linked_configuration_sha256"])
        if actual != record:
            raise EvidenceError("Firmware manifest differs from the measured image or inputs")
        # Inspection replays authoring and measures the ELF independently of
        # the producer's incremental budget projection and published JSON.
        report = resources.measure(args.image, args.resolved, args.resolved.parent / "resource-budget.json",
                                   require_cpu=True, allow_reference=actual["graph"]["allow_reference"])
        saved = load_json(args.image.with_suffix(".resources.json"), max_bytes=64 << 20)
        if canonical_digest(report) != canonical_digest(saved):
            raise EvidenceError("Resource report differs from the current ELF measurement")
        return record
    except (OSError, KeyError, ValueError, TypeError, StopIteration) as error:
        raise EvidenceError(f"Firmware verification failed: {error}") from error


def measure(args, linked=None, *, budget_status="passed"):
    image = args.image
    report = image.with_suffix(".resources.json")
    mapping = image.with_suffix(".map")
    artifacts = {"elf": file_identity(image), "binary": file_identity(image.with_suffix(".bin")),
                 "map": file_identity(mapping), "resources": file_identity(report)}
    audit = load_json(report, max_bytes=64 << 20)
    resolved = load_json(args.resolved, max_bytes=64 << 20)
    if "failure" in audit:
        raise EvidenceError(f"Firmware measurement failed: {audit['failure']}")
    if (audit["status"] != budget_status or
            bool(audit["violations"]) != (budget_status == "failed") or
            audit["elf"] != artifacts["elf"] or
            audit["resolved"] != file_identity(args.resolved) or
            audit["budget"] != file_identity(args.resolved.parent / "resource-budget.json") or
            audit["configuration_inputs"] != resolved_input_files(args.resolved, resolved)):
        raise EvidenceError("Unbound firmware resource report")
    check_generator(args.resolved)
    profile = checked_profile(args, resolved)
    for key, path in (("MAKE_PROGRAM", args.ninja), ("READELF", args.readelf)):
        if digest(path) != profile["toolchain"]["tools"][key]["sha256"]:
            raise EvidenceError(f"Different build tool for {key}")
    graph = image_graph(args, profile)
    loads = re.findall(r"^LOAD (.*)$", mapping.read_text(), re.MULTILINE)
    graph["link_inputs"] = [file_identity((args.build / path).resolve()) for path in loads
                            if path.endswith((".a", ".obj"))]
    if not graph["link_inputs"]:
        raise EvidenceError("Link map contains no object or library inputs")
    configuration = sha256_value(resolved["configuration_sha256"])
    manifest = {"schema_version": 1, "kind": "artifact_manifest",
                "physical_status": "not_executed", "target": args.target,
                "platform": args.platform, "profile": profile, "graph": graph,
                "image_sha256": sha256_value(resolved["image_sha256"]),
                "configuration_sha256": configuration,
                "linked_configuration_sha256": configuration if linked is None else sha256_value(linked),
                "resolved": audit["resolved"], "assembly": file_identity(profile["assembly"]),
                "profile_file": file_identity(args.profile),
                "generator": file_identity(args.resolved.parent / "generator-identity.json"),
                "generator_paths": file_identity(args.resolved.parent / "configuration_code_paths.json"),
                "layout": file_identity(args.resolved.parent / "memory.ld"),
                "configuration_inputs": audit["configuration_inputs"],
                "source_dependencies": resolved["source_dependencies"], "artifacts": artifacts}
    manifest["manifest_sha256"] = canonical_digest(manifest)
    return manifest


def publish(args):
    output = args.image.with_suffix(".manifest.json")
    if args.recheck:
        previous = read_manifest(output)
        receipt = previous_link(output, previous)
        manifest = measure(args, receipt["linked_configuration_sha256"],
                           budget_status=args.recheck)
        current = link_identity(manifest)
        if current != receipt:
            changed = [key for key in current if current[key] != receipt[key]]
            if "graph_sha256" in changed:
                changed.extend("graph." + key for key, value in manifest["graph"].items()
                               if previous["graph"].get(key) != value)
            raise EvidenceError("Changed image inputs require a fresh link: " +
                                ", ".join(changed))
        if args.recheck == "failed":
            require_closed_link(args, manifest["graph"])
            raise UnchangedOverrun("Unchanged firmware exceeds its resource budget")
    else:
        manifest = measure(args)
        atomic_json(link_receipt(output), link_identity(manifest))
    atomic_json(output, manifest)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--verify", type=Path)
    parser.add_argument("--source-root", type=Path)
    parser.add_argument("--native", action="store_true")
    for name in ("build", "profile", "resolved", "image"):
        parser.add_argument("--" + name, type=Path)
    for name in ("target", "platform", "ninja", "readelf"):
        parser.add_argument("--" + name)
    parser.add_argument("--recheck", nargs="?", choices=("passed", "failed"),
                        const="passed")
    args = parser.parse_args(argv)
    common = [args.build, args.profile, args.target, args.ninja]
    firmware = [args.resolved, args.image, args.platform, args.readelf]
    try:
        if args.verify:
            if any([*common, *firmware, args.native, args.recheck]):
                parser.error("--verify accepts only --source-root")
            record = verify_manifest(args.verify)
            if args.source_root:
                verify_input_root(record["configuration_inputs"], args.source_root)
            print(json.dumps(record))
        elif args.source_root or not all(common):
            parser.error("Graph requires --build, --profile, --target and --ninja")
        elif args.native:
            if any([*firmware, args.recheck]):
                parser.error("Native graph cannot consume MCU image arguments")
            args.build = args.build.absolute()
            print(json.dumps(image_graph(args, checked_profile(args))))
        elif all(firmware):
            publish(args)
        else:
            parser.error("Firmware requires --resolved, --image, --platform and --readelf")
    except UnchangedOverrun as error:
        # RecheckFirmware withdraws the rejected image without a second link.
        parser.exit(3, f"Image manifest rejected: {error}\n")
    except (OSError, KeyError, ValueError, TypeError) as error:
        parser.exit(1, f"Image manifest rejected: {error}\n")


if __name__ == "__main__":
    main()
