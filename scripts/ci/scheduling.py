"""Balance the actual build or analysis plan. Timing hints never select work."""
from itertools import zip_longest
from pathlib import Path, PurePosixPath
import statistics

from tools.dev.process import positive_integer
from tools.evidence.common import file_identity, load_json, sha256_value
from tools.evidence.identity import canonical_digest


def history(kind):
    """Use observed job milliseconds only for ordering; price new work at the median."""
    data = load_json(Path(__file__).with_name("scheduling_costs.json"))
    if kind == "native":
        costs = data["native_debug_ms"]
    else:
        column = ("tidy", "cppcheck").index(kind)
        costs = {key: values[column] for key, values in data["tidy_cppcheck_ms"].items()}
    return costs, round(statistics.median(costs.values()))


def distribute(weights, count, targets=()):
    """Place the longest tasks first, then charge shared links to their first consumer."""
    count = min(positive_integer(count, "shard count"), len(weights))
    if not count or any(type(cost) is not int or cost < 1 for cost in weights.values()):
        raise ValueError("Empty schedule or invalid estimated cost")
    totals = [0] * count
    # Re-running default after a prior consumer can restart ExternalProject custom steps.
    owners = {row["output"]: count - 1 for row in targets if row["requires_default"]}
    totals[-1] = sum(weights[key] for key in owners)
    for key in sorted(weights, key=weights.get, reverse=True):
        if key in owners:
            continue
        owner = min(range(count), key=totals.__getitem__)
        totals[owner] += weights[key]
        owners[key] = owner
    for row in targets:
        for item in row["inputs"]:
            if item in owners:
                owners[item] = min(owners[item], owners[row["output"]])
    groups = [[] for _ in totals]
    for key, owner in owners.items():
        groups[owner].append(key)
    return [{"index": index, "members": members,
             "estimated_ms": sum(weights[key] for key in members)}
            for index, members in enumerate(group for group in groups if group)]


def dispatch(shards):
    """Interleave balanced queues on a single bounded pool without a shard barrier."""
    waves = zip_longest(*(shard["members"] for shard in shards))
    return [index for wave in waves for index in wave if index is not None]


def plan(kind, parallel, count, contexts, compilation_count, **scope):
    if kind == "native":
        weights = {row["output"]: row["estimated_ms"] for row in scope["targets"]}
    else:
        weights = {row["index"]: row["estimated_ms"] for row in contexts}
    return {"schema": 1, "kind": kind, "parallel": parallel,
            "requested_shards": count, "contexts": contexts, **scope,
            "compilation_count": compilation_count,
            "shards": distribute(weights, count, scope.get("targets", ()))}


def execution(path, command, index, identity):
    """Bind one successful, separately retained attempt to the exact requested work."""
    record = load_json(path)
    if (record["command"] != list(command) or record["outcome"] != "completed"
            or record["exit_code"] != 0 or record["child_returncode"] != 0
            or not record["withdrawal_complete"] or not record["withdrawal_stable"]):
        raise ValueError("Execution receipt does not confirm the scheduled command")
    return {"index": index, "identity": identity, "receipt": file_identity(path),
            "exit_code": 0, "elapsed_ms": round(record["duration_seconds"] * 1000)}


def _native_membership(record, rows):
    targets = record["targets"]
    weights = {row["output"]: row["estimated_ms"] for row in targets}
    dependencies = {row["output"]: row["inputs"] for row in targets}
    if len(weights) != len(targets) or any(not name for name in weights):
        raise ValueError("Missing or duplicate build target")
    units = rows + record["excluded"]
    if len({row["output"] for row in units}) != len(units):
        raise ValueError("Duplicate object output")
    pending = {row["output"] for row in rows} | set(weights)
    for shard, result in zip(record["shards"][:-1], record["results"][:-1], strict=True):
        members = shard["members"]
        closure = set(members).union(*(dependencies[name] for name in members))
        if result["outputs"] != sorted(pending & closure):
            raise ValueError("Native shard did not produce its exact target subgraph")
        pending -= closure
    if record["results"][-1]["outputs"] != sorted(pending):
        raise ValueError("Default build did not complete the remaining object plan")
    identities = [canonical_digest(shard) for shard in record["shards"][:-1]]
    identities.append(sha256_value(record["graph_sha256"]))
    return weights, [row["compilation_index"] for row in units], identities


def _validate(record):
    expected = {key: value for key, value in record.items()
                if key not in ("status", "completed", "results", "plan_sha256")}
    if (record["status"] != "passed" or type(record["schema"]) is not int or record["schema"] != 1
            or canonical_digest(expected) != record["plan_sha256"]):
        raise ValueError("Incomplete or altered schedule")
    kind = record["kind"]
    if kind not in ("native", "tidy", "cppcheck"):
        raise ValueError("Unknown schedule kind")
    for key in ("parallel", "requested_shards", "compilation_count"):
        if type(record[key]) is not int or record[key] <= 0:
            raise ValueError("Invalid schedule count: " + key)
    sha256_value(record["database_sha256"])
    rows = record["contexts"]
    if not rows or len({sha256_value(row["identity"]) for row in rows}) != len(rows):
        raise ValueError("Missing or duplicate compilation contexts")
    if kind == "native":
        weights, indexes, identities = _native_membership(record, rows)
    else:
        weights = {row["index"]: row["estimated_ms"] for row in rows}
        if (any(type(i) is not int for i in weights) or list(weights) != list(range(len(rows)))
                or any(not row["compilation_indexes"] for row in rows)):
            raise ValueError("Missing or duplicate analysis context")
        indexes = [i for row in rows for i in row["compilation_indexes"]]
        identities = [row["identity"] for row in rows]
    if (len(indexes) != record["compilation_count"] or any(type(i) is not int for i in indexes)
            or sorted(indexes) != list(range(len(indexes)))):
        raise ValueError("Compilation membership differs from the actual database")
    expected_shards = distribute(weights, record["requested_shards"], record.get("targets", ()))
    if (canonical_digest(record["shards"]) != canonical_digest(expected_shards)
            or canonical_digest(record["completed"]) != canonical_digest(list(weights))):
        raise ValueError("Shard membership or completion differs from plan")
    seen = set()
    for i, (result, identity) in enumerate(zip(record["results"], identities, strict=True)):
        receipt = result["receipt"]
        path = PurePosixPath(receipt["path"].replace("\\", "/"))
        if (any(type(result[k]) is not int for k in ("index", "exit_code", "elapsed_ms"))
                or result["index"] != i or result["identity"] != identity
                or result["exit_code"] != 0 or result["elapsed_ms"] < 0
                or path.name != "receipt.json" or path in seen or receipt["size"] <= 0):
            raise ValueError("Mismatched or duplicate scheduled execution")
        if kind != "native":
            if path.parents[1].name != "analysis.attempts" or path.parents[2].name != str(i):
                raise ValueError("Analyzer receipt belongs to another context")
            sha256_value(result["database_sha256"])
        sha256_value(receipt["sha256"])
        seen.add(path)


def validate_schedule(record):
    """Validate membership and completion without accessing paths from a hosted report."""
    try:
        _validate(record)
    except (KeyError, TypeError, AttributeError, IndexError) as error:
        raise ValueError("Malformed schedule") from error


def completed(plan, results):
    members = ([row["output"] for row in plan["targets"]] if plan["kind"] == "native"
               else [row["index"] for row in plan["contexts"]])
    report = {**plan, "status": "passed", "plan_sha256": canonical_digest(plan),
              "completed": members, "results": results}
    validate_schedule(report)
    return report
