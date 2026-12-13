"""Review adapter recipes and replay retained captures without starting tools."""

from __future__ import annotations

from datetime import datetime
import hashlib
import math
import os
from pathlib import Path
import re

from tools.evidence.common import (
    fields, file_identity, load_json, regular_file, verify_file_identity,
)
from tools.evidence.identity import canonical_digest
from tools.hil import workloads
from tools.hil.observations import observation
from tools.hil.records import check_freshness, require
from tools.hil.station import PROBE_OPERATIONS, admit, operation_names


def capture_path(path: Path) -> Path:
    absolute = Path(path).absolute()
    require(not any(part.is_symlink()
                    for part in (absolute, *absolute.parents)),
            "acquisition paths must not traverse symlinks")
    return absolute


def review_recipe(recipe_path: Path, admission_path: Path) -> tuple[dict, dict]:
    recipe, admission = load_json(recipe_path), load_json(admission_path)
    require(admission.get("kind") == "hil_admission" and
            admission.get("status") == "ready", "ready admission required")
    paths = [verify_file_identity(admission[name]) for name in
             ("station", "fixture", "elf", "resolved", "resources")]
    rebuilt = admit(*paths)
    require(all(admission.get(key) == value for key, value in rebuilt.items()),
            "acquisition admission is stale or inconsistent")
    fields(recipe, {"schema_version", "kind", "admission_sha256", "workload",
                    "station_lock", "operations"})
    require(type(recipe["schema_version"]) is int and
            recipe["schema_version"] == 1 and
            recipe["kind"] == "hil_acquisition_recipe",
            "reviewed acquisition recipe required")
    require(recipe["admission_sha256"] == canonical_digest(admission),
            "acquisition recipe is not bound to admission")
    # Reuse the single protocol validator before any station adapter can run.
    workload = workloads.admitted_workload(recipe["workload"], admission)
    if "image" in admission:
        require(any(case["id"] == "station_binding" and
                    case["limits"]["identity_mismatches"]["maximum"] == 0
                    for case in workload["cases"]),
                "image smoke requires station binding with zero mismatches")
    lock = recipe["station_lock"]
    require(isinstance(lock, str) and Path(lock).is_absolute(),
            "absolute station-owned exclusive lock required")
    capture_path(Path(lock))
    steps = recipe["operations"]
    require(isinstance(steps, list) and
            [step.get("name") for step in steps] == operation_names(admission),
            "complete ordered acquisition operations required")
    station = load_json(paths[0])

    # The same executable and scripts commonly occur in every adapter. Each
    # pre/post operation review re-reads the full set of distinct identities.
    checked = {}

    def reviewed_file(identity):
        key = canonical_digest(identity)
        if key not in checked:
            checked[key] = verify_file_identity(identity)
        return checked[key]

    for step in steps:
        fields(step, {"name", "tool", "inputs", "arguments", "timeout_s",
                      "maximum_output_bytes"})
        tool = reviewed_file(step["tool"])
        require(os.access(tool, os.X_OK), "adapter tool is not executable")
        require(isinstance(step["inputs"], list) and
                0 < len(step["inputs"]) <= 64,
                "adapter input closure must be explicit and bounded")
        for identity in step["inputs"]:
            reviewed_file(identity)
        arguments = step["arguments"]
        require(isinstance(arguments, list) and 0 < len(arguments) <= 128 and
                all(isinstance(arg, str) and 0 < len(arg) <= 4096 and
                    "\x00" not in arg for arg in arguments),
                "bounded adapter argument array required")
        require({"{record}", "{session}", "{admission}"}.issubset(arguments),
                "adapter must receive fresh output, session and admission")
        require(type(step["timeout_s"]) is int and
                1 <= step["timeout_s"] <= 3600,
                "bounded adapter timeout required")
        require(type(step["maximum_output_bytes"]) is int and
                1 <= step["maximum_output_bytes"] <= 16 * 1024 * 1024,
                "bounded adapter output required")
        if step["name"] in PROBE_OPERATIONS:
            identities = [step["tool"], *step["inputs"]]
            require(station["probe"]["tool"] in identities,
                    "probe operation must bind the admitted tool bytes")
    return recipe, admission


def acquisition_plan(recipe_path: Path, admission_path: Path) -> dict:
    """Resolve reviewed inputs without opening instruments or starting tools."""
    recipe, admission = review_recipe(recipe_path, admission_path)
    return {
        "schema_version": 1, "kind": "hil_acquisition_plan",
        "status": "prepared_bound", "physical_status": "not_executed",
        "recipe": file_identity(recipe_path),
        "admission": file_identity(admission_path),
        "admission_sha256": canonical_digest(admission),
        "station_id": admission["station_id"], "board": admission["board"],
        "part": admission["part"], "chip_uid": admission["chip_uid"],
        "workload": recipe["workload"], "operations": recipe["operations"],
        "limits": "No equipment operated; reviewed adapters need execution",
    }


def observation_identity(path: Path, step: dict, token: str, admission: dict) -> dict:
    observation(path, step["name"], token, admission)
    return file_identity(path)


def replay_capture(identity, admission, now, maximum_age_s=86400):
    """Rebuild the exact recipe and inspect command streams without execution."""
    capture = load_json(verify_file_identity(identity))
    require(type(capture.get("schema_version")) is int and capture["schema_version"] == 1 and
            capture.get("kind") == "hil_acquisition_capture" and
            capture.get("status") == "captured" and
            capture.get("physical_status") == "executed_unqualified" and
            capture.get("admission_sha256") == canonical_digest(admission),
            "actual successful bounded acquisition capture required")
    recipe_path = verify_file_identity(capture["recipe"])
    admission_path = verify_file_identity(capture["admission"])
    plan = acquisition_plan(recipe_path, admission_path)
    require(plan["admission_sha256"] == canonical_digest(admission) and
            capture.get("workload") == plan["workload"],
            "capture recipe/admission identity mismatch")
    require(capture.get("station_quarantined") is False and
            not any(key in capture for key in ("failure", "cleanup_failure", "cancelled")),
            "failed acquisition or station quarantined")
    session = capture.get("session")
    require(isinstance(session, str) and re.fullmatch(r"[0-9a-f]{32}", session),
            "fresh capture session required")
    operations = capture.get("operations")
    require(isinstance(operations, list) and
            [step.get("name") for step in operations] == operation_names(admission),
            "complete acquisition operation sequence required")
    check_freshness(capture, maximum_age_s, now)
    output = Path(identity["path"]).parent

    def instant(value):
        return datetime.fromisoformat(value.replace("Z", "+00:00"))

    previous_finish = instant(capture["started_utc"])
    for step, reviewed in zip(operations, plan["operations"]):
        record_path = output / (step["name"] + ".observation.json")
        substitutions = {"{record}": str(record_path), "{session}": session,
                         "{admission}": str(admission_path),
                         "{elf}": str(verify_file_identity(admission["elf"])),
                         "{output}": str(output)}
        argv = [str(verify_file_identity(reviewed["tool"]))]
        argv.extend(substitutions.get(arg, arg) for arg in reviewed["arguments"])
        require(step.get("argv") == argv, "executed argv differs from reviewed recipe")
        check_freshness(step, maximum_age_s, now)
        require(instant(capture["started_utc"]) <= instant(step["started_utc"]) <=
                instant(step["finished_utc"]) <= instant(capture["finished_utc"]),
                "operation time leaves capture interval")
        require(previous_finish <= instant(step["started_utc"]),
                "acquisition operations overlap or reorder")
        previous_finish = instant(step["finished_utc"])
        require(type(step.get("elapsed_s")) in (int, float) and
                math.isfinite(step["elapsed_s"]) and
                0 <= step["elapsed_s"] <= reviewed["timeout_s"] + 5,
                "operation exceeds reviewed timeout and cleanup allowance")
        require(step.get("status") == "captured" and
                type(step.get("exit_code")) is int and step["exit_code"] == 0 and
                step.get("process_started") is True and "failure" not in step and
                not any(step.get(key) for key in
                        ("timed_out", "output_exceeded", "residual_processes", "cancelled")),
                "failed/skipped/unstarted acquisition operation")
        captured_bytes = 0
        for stream in ("stdout", "stderr"):
            stream_identity = step[stream]
            fields(stream_identity, {"path", "sha256", "size"})
            path = regular_file(stream_identity["path"], nonempty=False)
            require(path == output / (step["name"] + "." + stream + ".bin") and
                    type(stream_identity["size"]) is int and
                    0 <= stream_identity["size"] <= reviewed["maximum_output_bytes"] and
                    path.stat().st_size == stream_identity["size"],
                    "raw stream exceeds reviewed output bound")
            captured_bytes += stream_identity["size"]
            data = path.read_bytes()
            require(len(data) == stream_identity["size"] and
                    hashlib.sha256(data).hexdigest() == stream_identity["sha256"],
                    "acquisition raw stream changed")
        require(captured_bytes <= reviewed["maximum_output_bytes"],
                "combined raw streams exceed reviewed output bound")
        observed_path = verify_file_identity(step["observation"])
        require(observed_path == record_path, "observation leaves its capture operation")
        require(observation_identity(observed_path, reviewed, session, admission) == step["observation"],
                "observation identity changed")
    return capture, plan
