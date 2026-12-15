"""Opt-in local CRC feedback. Keep required CI, explicit side targets and release work intact."""

from pathlib import Path
import subprocess

from scripts.ci import assembly_chunks, impact_graph, verification_impact
from scripts.ci.qualification.evidence import (
    CRC_ASSEMBLY as ASSEMBLY, CRC_SOURCE as CRC, CRC_TARGET as TARGET, crc_compiler)
from scripts.ci.qualification.receipts import require
from tools.dev.dependencies import preset_selection
from tools.evidence.common import digest, load_json, sha256_value
from tools.testing.build_impact import frozen_assemblies, frozen_blobs


def _check_body(root, change):
    # The reviewed source has one include followed by plain C. Any change to that
    # boundary, comments or line splicing needs a fresh full observation.
    blobs = frozen_blobs(root, {s: change[s][2].encode() for s in ("before", "after")})
    header = b'#include "nexus/algorithms/crc.h"\n'
    prefix, marker, _ = blobs["before"].partition(header)
    lead, _, body = blobs["after"].partition(header)
    require(marker and lead == prefix and body.isascii() and body.strip() and
            not any(token in body for token in (
                b"#", b"%:", b"??", b"\\", b"/*", b"*/", b"//", b"_Pragma", b"__pragma")),
            "outside the reviewed CRC implementation body")


def _consumers(root, rows):
    """Use the declared fixtures and preset outputs, independently of the observation graph."""
    for row in rows:
        for case in row.get("cases", ()):
            name = case["name"]
            if not case["preset"]:
                command, = case["commands"]
                for fixture in assembly_chunks.provider_fixtures(command):
                    yield name, fixture.as_posix(), None
            else:
                for path in case["required"]:
                    if path.endswith(".elf"):
                        spec = preset_selection(root, case["preset"])
                        authored = Path(spec["assembly"]["path"]).relative_to(root)
                        yield name, authored.as_posix(), Path(path).stem


def _check_edges(graph, item, selected):
    deps = item["dependencies"]
    require(isinstance(deps, dict) and item["target"] in deps and
            (TARGET in deps) == selected and
            all(isinstance(v, list) and all(t in deps for t in v) for v in deps.values()),
            "incomplete target closure")
    edges = item["edges"]
    for values in (item["contexts"], edges["link"]):
        require(isinstance(values, list) and values and all(map(sha256_value, values)),
                "missing compile or link identity")
    generator = graph["generators"][sha256_value(item["generator"])]
    for paths in (edges["compile"], edges["configure"], edges["toolchain"], generator):
        require(isinstance(paths, list) and paths and all(p in graph["inputs"] for p in paths),
                "unknown compiler, configuration or generation input")
    require(item["assembly"] in edges["configure"] and
            not any(CRC in v for v in (edges["configure"], edges["toolchain"], generator)),
            "inconsistent or shared CRC input")


def _check_inventory(root, source, rows, graph):
    tree, current = frozen_assemblies(root, source["checkout"])
    require(tree == source["tree"] and ASSEMBLY in current, "changed ARM catalogue")
    pins = {p: v[2] for p, v in verification_impact.tree(root, source["checkout"]).items()
            if v[0] == "160000"}
    require(pins == graph["gitlinks"], "changed source pins")
    tool = crc_compiler(root)
    expected = list(_consumers(root, rows))
    remaining = set(expected)
    require(remaining and len(remaining) == len(expected), "empty or duplicate CI catalogue")
    providers = {name for name, _, target in expected if target is None}
    pending = set(current)
    omitted, manifests = {}, set()
    for key, item in graph["images"].items():
        path, target, workload = item["assembly"], item["target"], item["workload"]
        require(item["origin"] == current[path] and item["compiler"] == tool,
                "incompatible compiler or assembly origin")
        _check_edges(graph, item, key == "arm:" + ASSEMBLY)
        proof = sha256_value(item["manifest"])
        require(proof not in manifests, "duplicate manifest")
        manifests.add(proof)
        if workload == "empty":
            require(key == "arm:" + path and target == "nexus_firmware", "wrong ARM identity")
            pending.remove(path)
            if path != ASSEMBLY:
                omitted[key] = proof
        else:
            require(key == ":".join(("ci", workload, path, target)), "wrong CI identity")
            remaining.remove((workload, path, None if workload in providers else target))
            if workload in providers:
                omitted[key] = proof
    require(not pending and not remaining, "missing ARM assemblies or CI fixtures")
    return omitted


def _review(root, plan, path, trusted):
    source, impact = plan["source"], plan["impact"]
    require(not source["dirty"] and source["event"] == "push" and
            source["checkout"] == source["head"] and impact["history_verified"] and
            [r["path"] for r in impact["changes"]] == [CRC],
            "requires a clean, single private CRC edit")
    require(path and trusted, "missing reviewed graph or trusted digest")
    graph = load_json(path, max_bytes=64 << 20)
    prediction = impact_graph.shadow(root, graph, source["base"], source["head"], trusted)
    require(not prediction["force_full"], ", ".join(prediction["fallbacks"]))
    require(prediction["changes"] == impact["changes"] and
            prediction["selected"] == {"arm:" + ASSEMBLY: [CRC]},
            "CRC closure differs from reviewed workload")
    _check_body(root, impact["changes"][0])
    return _check_inventory(root, source, plan["obligations"], graph)


def select(root, plan, graph, trusted):
    """Start with every integration task. A failed proof never leaves a partial selection."""
    require(plan["profile"] == "fast", "fast feedback only")
    plan["policy"] = dict(plan["policy"], selection="private-crc-v1", selector=digest(__file__))
    try:
        excluded = _review(root, plan, graph, trusted)
    except (AttributeError, IndexError, KeyError, TypeError, ValueError, OSError,
            subprocess.SubprocessError) as error:
        plan["impact"] = dict(plan["impact"], mode="full", fallbacks=[str(error)])
        return
    keep = []
    for row in plan["obligations"]:
        name = row["id"]
        if name.startswith("provider-") and row.get("cases") and all(
                not c["preset"] for c in row["cases"]):
            plan["not_applicable"][name] = "no fixture compiles the changed CRC source"
            continue
        if name == "arm-empty":
            row.update(assemblies=[ASSEMBLY], reason="verified CRC input and consumer target")
        keep.append(row)
    plan["obligations"] = keep
    plan["impact"] = dict(plan["impact"], mode="private-crc", graph=trusted, shadow=False,
                          excluded=excluded, fallbacks=[])
