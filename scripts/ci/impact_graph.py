"""Rebuild ARM and consumer input closures. Forecasts never authorize a skip."""

from dataclasses import asdict
from hashlib import sha256
from pathlib import Path, PurePosixPath
import re
import subprocess
import tarfile

from scripts.ci import assembly_chunks, assembly_evidence, verification_impact as impact
from tools.evidence.common import digest, load_json, parse_json, regular_file, sha256_value
from tools.evidence.identity import canonical_digest
from tools.testing import build_impact


_MEMBERS = (".manifest.json", "/generator-identity.json", "/nexus-target-inputs.json")
_REPORTS = ["assembly-results/report.json", "assembly-results/observed.json"]


def _policy():
    return canonical_digest({Path(path).name: digest(path) for path in (
        __file__, impact.__file__, assembly_evidence.__file__, build_impact.__file__)})


def _members(source):
    """Read the same bounded inputs from a local tree or an unextracted worker archive."""
    if source.is_dir():
        for path in source.rglob("*.json"):
            name = path.relative_to(source).as_posix()
            if name.endswith(_MEMBERS):
                if regular_file(path).stat().st_size > 64 << 20:
                    raise ValueError("oversized graph member " + name)
                yield name, path.read_bytes()
        return
    seen = set()
    try:
        with tarfile.open(regular_file(source), "r|*") as bundle:
            for entry in bundle:
                if not entry.name.endswith(_MEMBERS):
                    continue
                name = entry.name.removeprefix("./")
                path = PurePosixPath(name)
                if (not entry.isreg() or not 0 < entry.size <= 64 << 20 or name in seen
                        or path.is_absolute() or ".." in path.parts or path.as_posix() != name):
                    raise ValueError("invalid or repeated graph member " + name)
                seen.add(name)
                yield name, bundle.extractfile(entry).read()
    except (tarfile.TarError, EOFError) as error:
        raise ValueError("invalid or truncated evidence archive") from error


def _bind(inputs, path, value):
    if inputs.setdefault(path, sha256_value(value)) != value:
        raise ValueError("conflicting source identities for " + path)


def _verify_sources(root, base, inputs):
    tree = impact.tree(root, base)
    modules = tuple(name + "/" for name, row in tree.items() if row[0] == "160000")
    blobs = {}
    for name in inputs:
        if name.startswith(modules):
            continue  # Pinned by the parent gitlink, never eligible for private selection.
        if name not in tree or tree[name][0] not in ("100644", "100755"):
            raise ValueError("untracked input in observed graph " + name)
        blobs[name] = tree[name][2].encode()
    for name, raw in build_impact.frozen_blobs(root, blobs).items():
        if sha256(raw).hexdigest() != inputs[name]:
            raise ValueError("observed input differs from baseline " + name)
    return {name: row[2] for name, row in tree.items() if row[0] == "160000"}


def _image(name, raw, inputs):
    record = parse_json(raw)
    identity = record.pop("manifest_sha256")
    target = record["target"]
    if (record["schema_version"] != 1 or record["kind"] != "artifact_manifest" or
            record["physical_status"] != "not_executed" or
            PurePosixPath(name).name != target + ".manifest.json" or
            canonical_digest(record) != identity):
        raise ValueError("invalid firmware manifest " + name)
    record["manifest_sha256"] = identity
    profile, graph = record["profile"], record["graph"]
    source = PurePosixPath(profile["source_root"])
    observed = assembly_evidence.project(record, source)

    def authored(item):
        path = PurePosixPath(item["path"]).relative_to(source).as_posix()
        _bind(inputs, path, item["sha256"])
        return path

    assembly = authored(record["assembly"])
    configuration = sorted(authored(item["file"]) for item in record["configuration_inputs"])
    compiled = sorted({path for unit in observed["contexts"].values() for path in unit["inputs"]})
    for path in compiled:
        _bind(inputs, path, graph["files"][(source / path).as_posix()])
    if (assembly not in configuration or not source.is_absolute() or not compiled or
            profile["assembly"] != record["assembly"]["path"] or
            not graph["link_inputs"] or not graph["link_command"]):
        raise ValueError("incomplete configuration or link in " + name)
    lock = authored(profile["toolchain"]["lock"])
    compiler = sha256_value(profile["languages"]["C"]["compiler"]["sha256"])
    # Context identities cover the actual options, language, working directory and
    # hashes of every include. Keep the manifest digest for per-unit reconstruction.
    image = dict(assembly=assembly, target=target, manifest=identity, profile=observed["profile"],
                 configuration=sha256_value(record["configuration_sha256"]),
                 image=sha256_value(record["image_sha256"]), compiler=compiler,
                 elf=sha256_value(record["artifacts"]["elf"]["sha256"]),
                 contexts=sorted(observed["contexts"]), dependencies=observed["dependencies"],
                 generator=sha256_value(record["generator"]["sha256"]),
                 layout=sha256_value(record["layout"]["sha256"]),
                 link=canonical_digest([graph["link_command"], graph["link_inputs"]]),
                 edges=dict(compile=compiled, configure=configuration, toolchain=[lock],
                            link=[sha256_value(item["sha256"]) for item in graph["link_inputs"]]))
    return record, observed, image


def _batches(root, ci, base, tree):
    from scripts.ci.qualification.evidence import read_reports

    plan = load_json(ci / "plan.json", max_bytes=64 << 20)
    source = plan["source"]
    if (plan["kind"] != "verification-plan" or source["checkout"] != base or
            source["tree"] != tree or source.get("dirty", False) is not False):
        raise ValueError("CI plan does not identify the baseline")
    pending = {case.name: asdict(case) for _, _, case in assembly_chunks.select(root)}
    seen = set()
    for row in plan["obligations"]:
        if "cases" not in row:
            continue
        batch = row["id"]
        if (not re.fullmatch("[a-zA-Z0-9_-]+", batch) or batch in seen or not row["cases"] or
                row["reports"] != _REPORTS):
            raise ValueError("invalid assembly chunk " + batch)
        seen.add(batch)
        for case in row["cases"]:
            if canonical_digest(pending.pop(case["name"], None)) != canonical_digest(case):
                raise ValueError("missing, repeated or changed case " + case["name"])
        folder = ci / ("assemblies-" + batch)
        read_reports(folder, row, source, root=root)
        observed = load_json(folder / _REPORTS[1], max_bytes=64 << 20)
        yield folder / "assembly-evidence.tgz", row["cases"], observed["images"]
    if not seen or pending:
        raise ValueError("incomplete CI case inventory")


def build(root, base, arm, ci):
    """Bind every expected ARM assembly and CI workload to its observed target closure."""
    if not re.fullmatch("[0-9a-f]{40}", base):
        raise ValueError("expected a complete baseline commit")
    tree, assemblies = build_impact.frozen_assemblies(root, base)
    images, receipts, inputs, generators, dependencies = {}, {}, {}, {}, {}

    def collect(path, cases=None, observed=None):
        for name, raw in _members(path):
            if name.endswith("/generator-identity.json"):
                identity = sha256(raw).hexdigest()
                if identity not in generators:
                    files = parse_json(raw)["files"]
                    generators[identity] = sorted(item["path"] for item in files)
                    for item in files:
                        _bind(inputs, item["path"], item["sha256"])
                continue
            if name.endswith("/nexus-target-inputs.json"):
                receipt = parse_json(raw)
                assembly = receipt["assembly"]
                paths = receipt["inputs"]
                if (cases is not None or receipt["schema"] != 1 or receipt["tree"] != tree or
                        assembly in receipts or paths != sorted(set(paths)) or
                        name != str(PurePosixPath(assembly).with_suffix("")) + "/nexus-target-inputs.json" or
                        sha256("\0".join(paths).encode()).hexdigest() != receipt["sha256"]):
                    raise ValueError("invalid ARM input receipt " + name)
                receipts[assembly] = set(paths)
                continue
            record, projection, image = _image(name, raw, inputs)
            for pin in record["source_dependencies"]:
                if pin.get("kind") == "vendor-source-import":
                    _bind(inputs, pin["path"] + "/source.lock.json", pin["lock_sha256"])
                    continue
                if dependencies.setdefault(pin["path"], pin["commit"]) != pin["commit"]:
                    raise ValueError("inconsistent dependency pin")
            assembly = image["assembly"]
            if assembly not in assemblies:
                raise ValueError("unknown firmware assembly " + assembly)
            image["origin"] = assemblies[assembly]
            if cases is None:
                identity = "arm:" + assembly
                workload = [u for u in record["graph"]["compilations"]
                            if u["source"].endswith("/tools/measurement/workload.c")]
                if (len(workload) != 1 or "-DNEXUS_WORKLOAD_empty=1" not in workload[0]["command"].split()
                        or name != str(PurePosixPath(assembly).with_suffix("")) +
                        "/bin/nexus_firmware.manifest.json"):
                    raise ValueError("unexpected ARM workload " + name)
                image["workload"] = "empty"
            else:
                if projection != observed.pop(name, None):
                    raise ValueError("manifest does not match observed CI graph " + name)
                case, = [c for c in cases if ("build/" + name).startswith(c["directory"] + "/")]
                image["workload"] = case["name"]
                identity = ":".join(("ci", case["name"], assembly, image["target"]))
            if identity in images:
                raise ValueError("duplicate image " + identity)
            images[identity] = image
        if observed:
            raise ValueError("missing CI manifests")

    collect(arm)
    if (not assemblies or assemblies.keys() != receipts.keys() or
            images.keys() != {"arm:" + name for name in assemblies}):
        raise ValueError("incomplete ARM manifest or input inventory")
    for assembly, paths in receipts.items():
        image = images["arm:" + assembly]
        edges = image["edges"]
        if paths != set(edges["compile"] + edges["configure"] + generators.get(image["generator"], [])):
            raise ValueError("ARM input receipt differs from observed dependencies " + assembly)
    for archive, cases, observed in _batches(root, ci, base, tree):
        collect(archive, cases, observed)
    pins = _verify_sources(root, base, inputs)
    if (not dependencies.items() <= pins.items() or len(images) <= len(assemblies) or
            len({row["compiler"] for row in images.values()}) != 1 or
            any(not generators.get(row["generator"]) for row in images.values())):
        raise ValueError("incompatible dependency, compiler or generator identities")
    return dict(schema=1, kind="impact-graph", baseline=base, tree=tree, policy=_policy(),
                images=images, generators=generators, inputs=inputs, gitlinks=pins)


def _directives(raw):
    # A changed include or macro can invalidate a historical closure. Also expand
    # on ambiguous source encodings or multiline directive changes.
    if b"\0" in raw:
        raise ValueError("non-text source")
    lines = raw.replace(b"\\\r\n", b"").replace(b"\\\n", b"").splitlines()
    return [line for line in lines if b"#" in line or b"%:" in line or b"??=" in line]


def _private_inputs(root, graph, changes):
    if not changes or not all(map(assembly_evidence.is_private_change, changes)):
        raise ValueError("empty, shared, added, removed or reclassified input")
    contents = build_impact.frozen_blobs(root, {
        (change["path"], side): change[side][2].encode()
        for change in changes for side in ("before", "after")})
    paths = {item["path"] for item in changes}
    for path in paths:
        old = contents[path, "before"]
        if sha256(old).hexdigest() != graph["inputs"].get(path):
            raise ValueError("absent or stale observed source " + path)
        if _directives(old) != _directives(contents[path, "after"]):
            raise ValueError("changed preprocessor inputs " + path)
    return paths


def shadow(root, graph, base, head, graph_sha256, *, full=None, affected=None):
    """Project a private edit onto observed images. Any uncertainty forces the full matrix."""
    selected, excluded, reasons, changes = {}, {}, [], []
    comparison = "not_executed"
    images = {}
    policy = _policy()
    try:
        if (not re.fullmatch("[0-9a-f]{40}", head) or not re.fullmatch("[0-9a-f]{40}", base) or
                canonical_digest(graph) != sha256_value(graph_sha256) or
                graph["schema"] != 1 or graph["kind"] != "impact-graph" or
                graph["baseline"] != base or graph["policy"] != policy or
                graph["tree"] != impact.git(root, "rev-parse", base + "^{tree}").decode().strip()):
            raise ValueError("graph, policy or baseline identity mismatch")
        if not isinstance(graph["images"], dict):
            raise ValueError("invalid graph inventory")
        images = graph["images"]
        impact.git(root, "merge-base", "--is-ancestor", base, head)
        changes = impact.differences(root, base, head)
        paths = _private_inputs(root, graph, changes)
        observed = set()
        for key, row in images.items():
            matches = paths.intersection(row["edges"]["compile"])
            if matches:
                selected[key] = sorted(matches)
                observed.update(matches)
            else:
                excluded[key] = row["manifest"]
        if observed != paths:
            raise ValueError("no observed closure for " + ", ".join(sorted(paths - observed)))
        if full is not None or affected is not None:
            comparison = impact.compare(full or {}, affected or {}, expected_full=images,
                                        expected_affected=selected)
            if comparison["force_full"]:
                reasons.append("incomplete, inconsistent or missed shadow result")
    except (OSError, ValueError, TypeError, KeyError, AttributeError, subprocess.SubprocessError) as error:
        reasons.append(str(error))
    if reasons:
        selected = dict.fromkeys(images, ["full matrix fallback"])
        excluded = {}
    return dict(schema=1, kind="impact-shadow", shadow=True, qualification=False,
                baseline=base, candidate=head, graph=graph_sha256, policy=policy, changes=changes,
                selected=selected, excluded=excluded, fallbacks=reasons, force_full=bool(reasons),
                fallback_scopes=["all"] if reasons else [],
                retain_full=["native", "tools", "docs", "sdk", "static", "esp-hosted",
                             "arch", "threadx", "os-security", "style", "native-consumers"],
                comparison=comparison)
