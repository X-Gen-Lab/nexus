"""Archive exact assembly outputs and project observed File API and Ninja dependencies."""

import argparse
import gzip
import hashlib
import os
from pathlib import Path, PurePosixPath
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parents[2]
if __package__ in (None, ""):
    sys.path.insert(0, str(ROOT))

from scripts.ci import assembly_chunks
from tools.dev.dependencies import preset_selection
from tools.evidence.common import (atomic_json, digest, load_json, regular_file,
                                   sha256_value, verify_file_identity)
from tools.evidence.identity import canonical_digest
from tools.measurement.artifacts import read_manifest


def pack(build, directories, output):
    """Keep long and hidden paths. Publish only after a byte-for-byte round trip."""
    if output.exists() or not directories:
        raise ValueError("bundle requires fresh output and explicit case directories")
    files = {}
    for folder in directories:
        if (folder == build or not folder.is_relative_to(build) or
                folder.resolve() != folder or not folder.is_dir()):
            raise ValueError(f"invalid assembly root {folder}")
        count = 0
        for file in sorted(folder.rglob("*")):
            if file.is_symlink():
                raise ValueError(f"unexpected symlink {file}")
            if file.is_dir():
                continue
            name = file.relative_to(build).as_posix()
            if name in files or not file.is_file():
                raise ValueError(f"invalid or repeated member {name}")
            count += 1
            files[name] = file
        if not count:
            raise ValueError(f"empty output {folder}")
    members = {}
    with tempfile.TemporaryDirectory(dir=output.parent) as temporary:
        path = Path(temporary) / "outputs.tgz"
        with path.open("xb") as raw, gzip.GzipFile(
                fileobj=raw, filename="", mode="wb", compresslevel=3, mtime=0) as stream:
            with tarfile.open(fileobj=stream, mode="w|", format=tarfile.GNU_FORMAT) as archive:
                for name, file in sorted(files.items()):
                    stat = file.stat()
                    info = tarfile.TarInfo(name)
                    info.size = stat.st_size
                    info.mode = stat.st_mode & 0o7777
                    with file.open("rb") as data:
                        members[name] = (info.size, info.mode,
                                         hashlib.file_digest(data, "sha256").hexdigest())
                        data.seek(0)
                        archive.addfile(info, data)
        replay = {}
        with tarfile.open(path, "r|gz") as archive:
            for item in archive:
                if not item.isreg() or item.name in replay:
                    raise ValueError("invalid archive member")
                with archive.extractfile(item) as stream:
                    replay[item.name] = (item.size, item.mode,
                                         hashlib.file_digest(stream, "sha256").hexdigest())
        if replay != members:
            raise ValueError("assembly archive differs from selected files")
        os.replace(path, output)
    return dict(count=len(members), members=canonical_digest(members),
                bytes=output.stat().st_size, sha256=digest(output))


def project(record, root):
    """Consume the exact target and VALID depfile closure recorded by image_graph."""
    graph = record["graph"]
    targets = graph["targets"]
    policy = canonical_digest(record["profile"])
    contexts = {}
    for unit in graph["compilations"]:
        target = unit["target"]
        fields = {k: unit[k] for k in ("language", "source", "directory", "command", "inputs")}
        context = canonical_digest({"profile": policy, "unit": fields,
                                    "inputs": [graph["files"][p] for p in unit["inputs"]]})
        if (context != unit["context_sha256"] or context in contexts or target not in targets
                or not unit["ninja"]["command_hash"] or unit["source"] not in unit["inputs"]):
            raise ValueError("inconsistent target or compiler context")
        paths = [PurePosixPath(p) for p in unit["inputs"]]
        contexts[context] = dict(target=target, inputs=sorted(
            p.relative_to(root).as_posix() for p in paths
            if p.is_relative_to(root) and not p.is_relative_to(root / "build")))
    if not contexts or record["target"] not in targets:
        raise ValueError("no observed target closure")
    return dict(assembly=record["assembly"]["sha256"], profile=policy,
                manifest=record["manifest_sha256"], contexts=contexts,
                dependencies={name: entry["dependencies"] for name, entry in targets.items()})


def _contexts(graph):
    """Keep the image in the key. Several images may share a compiler context."""
    if graph["schema"] != 1 or not graph["images"]:
        raise ValueError("missing observed images")
    records = {}
    for name, image in graph["images"].items():
        if not image["contexts"]:
            raise ValueError("missing compiler contexts")
        for identity, unit in image["contexts"].items():
            if not unit["target"] or not isinstance(unit["inputs"], list):
                raise ValueError("invalid compiler context")
            records[name, identity] = unit
    return records


def _unavailable():
    return dict(full=True, shadow=True, comparison="unavailable",
                reason="incomplete or incompatible observation sets")


def is_private_change(change):
    """Only a modification to an existing, still owned implementation is eligible."""
    path = change["path"]
    return (path.startswith(("drivers/", "components/", "soc/")) and
            path.endswith((".c", ".cpp")) and bool(change["old"]) and
            change["old"] == change["new"] != "unowned" and
            all(change[key] and change[key][:2] == ["100644", "blob"]
                for key in ("before", "after")))


def affected(changes, old, new):
    """Check private-source predictions against both complete compiler graphs."""
    full = dict(full=True, shadow=True, comparison="full",
                reason="unknown or shared input or ownership")
    try:
        before, after = _contexts(old), _contexts(new)
        if old["images"].keys() != new["images"].keys() or any(
                not image[field] or image[field] != new["images"][name][field]
                for name, image in old["images"].items()
                for field in ("profile", "assembly", "dependencies")):
            return _unavailable()
        paths = set()
        for change in changes:
            if not is_private_change(change):
                return full
            paths.add(change["path"])
        selected, targets, observed = set(), set(), set()
        for graph in (before, after):
            for key, unit in graph.items():
                matches = paths.intersection(unit["inputs"])
                if matches:
                    observed.update(matches)
                    selected.add(key)
                    targets.add(unit["target"])
        if not paths or observed != paths:
            return full
    except (ValueError, KeyError, TypeError, AttributeError):
        return _unavailable()

    # One recompilation normally retires one identity and adds another.
    changed = {key for key in before.keys() | after.keys()
               if before.get(key) != after.get(key)}
    missed = [dict(image=name, context=identity)
              for name, identity in sorted(changed - selected)]
    counts = dict(changed_contexts=len(changed), missed_contexts=missed)
    if missed:
        return dict(full=True, shadow=True, comparison="missed", **counts,
                    reason="changed compiler contexts outside the prediction")
    return dict(full=False, shadow=True, comparison="covered", **counts,
                images=sorted({name for name, _ in selected}), targets=sorted(targets),
                contexts=sorted({identity for _, identity in selected}),
                reason="private source in observed target closure")


def _expected_images(root, cases):
    from scripts.ci.provider_assemblies import fixture_directory

    for case in cases:
        folder = PurePosixPath(case["directory"]).relative_to("build")
        if not case["preset"]:
            fixtures = assembly_chunks.provider_fixtures(case["commands"][0])
            for index, path in enumerate(fixtures):
                build = folder / fixture_directory(index, path)
                yield build / "bin", None, digest(root / path)
        else:
            for name in case["required"]:
                if name.endswith(".elf"):
                    selected = preset_selection(root, case["preset"])
                    image = folder / name
                    yield image.parent, image.stem, selected["assembly"]["sha256"]


def validate_images(cases, images, root=ROOT):
    """Require one image per provider TOML or preset ELF and none for host builds."""
    try:
        pending = {}
        for directory, target, assembly in _expected_images(root, cases):
            key = directory, target
            if key in pending:
                raise ValueError(f"duplicate planned image: {directory}")
            pending[key] = assembly
        seen = set()
        for name, image in images.items():
            path = PurePosixPath(name)
            target = path.name.removesuffix(".manifest.json")
            key = path.parent, target
            if key not in pending:
                key = path.parent, None
            identity = sha256_value(image["manifest"])
            sha256_value(image["profile"])
            if (not target or path.as_posix() != name or not name.endswith(".manifest.json")
                    or identity in seen or pending.pop(key) != image["assembly"]):
                raise ValueError("unplanned or duplicated image: " + name)
            seen.add(identity)
            dependencies = image["dependencies"]
            if not isinstance(dependencies, dict) or any(
                    not isinstance(edges, list) or not set(edges) <= dependencies.keys()
                    for edges in dependencies.values()):
                raise ValueError("invalid image dependencies: " + name)
            observed = set()
            for context, unit in image["contexts"].items():
                sha256_value(context)
                if (unit["target"] not in dependencies or not isinstance(unit["inputs"], list)
                        or not all(isinstance(p, str) and p for p in unit["inputs"])):
                    raise ValueError("invalid image context: " + name)
                observed.add(unit["target"])
            if {target, target + "_nexus_startup"} - observed:
                raise ValueError("incomplete image contexts: " + name)
        if pending:
            raise ValueError("missing assembly images: " + str(list(pending)))
    except (KeyError, TypeError, AttributeError, IndexError) as error:
        raise ValueError(f"unmatched or invalid assembly image: {error}") from error


def validate_provider(root, case, checkout):
    """Reject an incomplete audit even if every link produced a manifest."""
    from scripts.ci.arch_compile import digest as input_identity

    report = load_json(root / case.directory / "report.json", max_bytes=64 << 20)
    fixtures = assembly_chunks.provider_fixtures(case.commands[0])
    source = report.get("source_before")
    if (report.get("kind") != "selected_provider_assembly_matrix"
            or report.get("status") != "passed"
            or report.get("physical_status") != "not_executed"
            or report.get("source_inputs_stable") is not True
            or report.get("tools_stable") is not True
            or not source or source != report.get("source_after")
            or (checkout and source.get("commit") != checkout)
            or type(report.get("fixture_count")) is not int
            or report["fixture_count"] != len(fixtures)):
        raise ValueError("incomplete provider audit: " + case.name)
    for path, row in zip(fixtures, report.get("fixtures", []), strict=True):
        if row.get("status") != "passed" or row.get("assembly") != input_identity(root / path):
            raise ValueError("wrong or incomplete provider fixture: " + str(path))


def validate_commands(cases, result, root=ROOT):
    """Check the original command attempts before binding results to the bundle."""
    from scripts.ci.verification_reports import command_receipt

    remaining = set(result.glob("*/*.attempts/*/receipt.json"))
    for case in cases:
        for index, argv in enumerate(case["commands"]):
            folder = result / case["name"] / f"{index}.attempts"
            matches = list(folder.glob("*/receipt.json"))
            if len(matches) != 1:
                raise ValueError(f"expected one assembly command receipt in {folder}")
            attempt, = matches
            remaining.remove(attempt)
            if (command_receipt(attempt, case["name"]) != [sys.executable, *argv]
                    or load_json(attempt)["cwd"] != str(root.resolve())):
                raise ValueError("wrong assembly command: " + case["name"])
    if remaining:
        raise ValueError("unexpected assembly command attempts")


def bundle(root, chunk, *, output=None):
    from scripts.ci.qualification.receipts import check_chunk

    group = assembly_chunks.plan(root)[chunk]
    build = root / "build"
    output = assembly_chunks.report_root(root, group, output)
    result = output / "assembly-results"
    report = load_json(result / "report.json")
    contract, = assembly_chunks.contracts({chunk: group})
    check_chunk(contract, report, dict(checkout=os.environ.get("GITHUB_SHA"),
                run_id=os.environ.get("GITHUB_RUN_ID"), attempt=os.environ.get("GITHUB_RUN_ATTEMPT")))
    validate_commands(contract["cases"], result, root)
    observed = result / "observed.json"
    if observed.exists() or observed.is_symlink():
        raise ValueError("assembly observation must be fresh")
    directories = [root / case.directory for case in group]
    images = {}
    for case, folder in zip(group, directories, strict=True):
        for required in case.required:
            regular_file(folder / required)
        if not case.preset:
            validate_provider(root, case, report["source"])
        for path in sorted(folder.rglob("*.manifest.json")):
            name = path.relative_to(build).as_posix()
            record = read_manifest(path)
            for kind, suffix in (("elf", ".elf"), ("map", ".map"),
                                 ("binary", ".bin"), ("resources", ".resources.json")):
                artifact = verify_file_identity(record["artifacts"][kind])
                if artifact != path.with_name(record["target"] + suffix):
                    raise ValueError("artifact belongs to another image: " + name)
            images[name] = project(record, PurePosixPath(root.as_posix()))
    validate_images(contract["cases"], images, root)
    archive = pack(build, directories, output / "assembly-evidence.tgz")
    atomic_json(observed, dict(schema=1, source=report["source"],
                chunk=chunk, assembly=report["digest"], images=images, archive=archive))


def observations(directory, expected):
    """Only use the graph whose hash was reported by the completed worker."""
    from scripts.ci.qualification.receipts import aggregate

    summary = load_json(directory / "summary.json")
    checked = aggregate(expected, summary["results"])
    if canonical_digest(summary) != canonical_digest(checked):
        raise ValueError("summary and execution set differ")
    batches = {row["id"]: row for row in expected["obligations"] if "cases" in row}
    images, cases = {}, {}
    key = "assembly-results/observed.json"
    for receipt in checked["results"]:
        if key not in receipt["reports"]:
            continue
        chunk = receipt["id"]
        batch = batches.pop(chunk)
        path = directory / ("assemblies-" + chunk) / key
        graph = load_json(path, max_bytes=64 << 20)
        if (digest(path) != receipt["reports"][key] or graph["schema"] != 1
                or graph["source"] != receipt["checkout"] or graph["chunk"] != chunk
                or graph["assembly"] != batch["assembly"] or not batch["cases"]
                or images.keys() & graph["images"].keys()):
            raise ValueError("incomplete or conflicting graph")
        for case in batch["cases"]:
            if case["name"] in cases:
                raise ValueError("duplicate assembly case")
            cases[case["name"]] = case
        images.update(graph["images"])
    if batches or not cases or not images:
        raise ValueError("missing observed assembly contexts")
    return dict(schema=1, images=images, cases=cases)


def shadow(before, after):
    """The absence of either reviewed snapshot cannot justify a negative selection."""
    try:
        left = load_json(before / "plan.json", max_bytes=64 << 20)
        right = load_json(after / "plan.json", max_bytes=64 << 20)
        if (left["source"]["checkout"] != right["source"]["base"] or
                right["impact"].get("history_verified") is not True):
            raise ValueError("baseline does not match old graph")
        old = observations(before, left)
        new = observations(after, right)
        # Every batch is bound to its own run. Compare the actual cases across runs.
        if old["cases"] != new["cases"]:
            raise ValueError("assembly inventory changed")
        return affected(right["impact"]["changes"], old, new)
    except (ValueError, TypeError, AttributeError, KeyError, OSError):
        return _unavailable()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    command = parser.add_mutually_exclusive_group(required=True)
    command.add_argument("--chunk")
    command.add_argument("--shadow", type=Path, nargs=2, metavar=("BEFORE", "AFTER"))
    parser.add_argument("--output", type=Path, help="absolute report root (default: build)")
    args = parser.parse_args()
    if args.chunk:
        bundle(ROOT, args.chunk, output=args.output)
    elif args.output:
        parser.error("--output requires --chunk")
    else:
        import json
        print(json.dumps(shadow(*args.shadow), sort_keys=True))


if __name__ == "__main__":
    main()
