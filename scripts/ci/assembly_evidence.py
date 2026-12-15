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
from tools.evidence.common import atomic_json, digest, load_json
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
            path = change["path"]
            if (not path.startswith(("drivers/", "components/", "soc/")) or
                    not path.endswith((".c", ".cpp")) or not change["old"] or
                    change["old"] != change["new"] or change["old"] == "unowned" or
                    not all(change[key] and change[key][:2] == ["100644", "blob"]
                            for key in ("before", "after"))):
                return full
            paths.add(path)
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


def bundle(root, chunk):
    group = assembly_chunks.plan(root)[chunk]
    build = root / "build"
    result = build / "assembly-results"
    report = load_json(result / "report.json")
    if report["chunk"] != chunk or report["digest"] != assembly_chunks.digest(group):
        raise ValueError("archive plan differs from execution")
    directories = [root / case.directory for case in group]
    images = {}
    for folder in directories:
        for path in sorted(folder.rglob("*.manifest.json")):
            name = path.relative_to(build).as_posix()
            images[name] = project(read_manifest(path), PurePosixPath(root.as_posix()))
    archive = pack(build, directories, build / "assembly-evidence.tgz")
    atomic_json(result / "observed.json", dict(schema=1, source=report["source"],
                chunk=chunk, assembly=report["digest"], images=images, archive=archive))


def observations(directory, expected):
    """Only use the graph whose hash was reported by the completed worker."""
    from scripts.ci.verification import aggregate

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
    args = parser.parse_args()
    if args.chunk:
        bundle(ROOT, args.chunk)
    else:
        import json
        print(json.dumps(shadow(*args.shadow), sort_keys=True))


if __name__ == "__main__":
    main()
