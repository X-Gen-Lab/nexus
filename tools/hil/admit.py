#!/usr/bin/env python3
"""Offline HIL admission and raw-evidence validation; never operate equipment."""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import math
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.evidence.common import (
    EvidenceError, atomic_json, fields, file_identity, identifier, load_json,
    verify_file_identity,
)
from tools.evidence.identity import canonical_digest
from tools.hil import smoke
from tools.hil.records import require
from tools.hil.station import (
    GD32_EVAL, GD32_LIANGSHAN, IMAGES, IMAGE_NAMES, MAINTAINED_BOARD_TARGETS,
    PROBE_OPERATIONS, SOFTWARE_REFERENCE_BOARD_TARGETS, admit, operation_names,
    validate_console, validate_fixture, validate_station,
)


def validate_raw(raw: dict, admission: dict, *, maximum_age_s: int = 86400,
                 now: datetime | None = None) -> dict:
    """A host/model or stale/empty/all-skipped report cannot qualify hardware."""
    image = "image" in admission
    fields(raw, ({"capture"} if image else set()) | {"schema_version", "kind", "status", "started_utc", "finished_utc",
        "station_id", "board", "part", "chip_uid", "elf_sha256",
        "resolved_sha256", "admission_sha256", "operations", "tests", "metrics"})
    require(type(raw["schema_version"]) is int and raw["schema_version"] == 1
            and raw["kind"] == "physical_hil" and
            raw["status"] == "passed", "passing physical raw evidence required")
    require(type(maximum_age_s) is int and maximum_age_s > 0,
            "positive evidence freshness limit required")
    try:
        require(isinstance(raw["started_utc"], str) and
                isinstance(raw["finished_utc"], str), "timestamp strings required")
        started = datetime.fromisoformat(raw["started_utc"].replace("Z", "+00:00"))
        finished = datetime.fromisoformat(raw["finished_utc"].replace("Z", "+00:00"))
    except (TypeError, ValueError) as error:
        raise EvidenceError("invalid physical evidence timestamps") from error
    now = now or datetime.now(timezone.utc)
    require(started.tzinfo is not None and finished.tzinfo is not None,
            "UTC-offset physical timestamps required")
    require(started <= finished <= now and
            (now - started).total_seconds() <= maximum_age_s,
            "physical report stale or future-dated")
    for key in ("station", "fixture", "elf", "resolved", "resources"):
        verify_file_identity(admission[key])
    # A caller can rehash edited metadata without ever passing admission.
    # Rebuild the actual fixture/station/firmware policy at this public boundary.
    rebuilt = admit(*(Path(admission[key]["path"]) for key in
                      ("station", "fixture", "elf", "resolved", "resources")))
    require(all(admission.get(key) == value for key, value in rebuilt.items()),
            "raw physical admission differs from revalidated artifacts")
    for key in ("station_id", "board", "part", "chip_uid"):
        require(raw[key] == admission[key], "raw physical identity mismatch: " + key)
    require(raw["elf_sha256"] == admission["elf"]["sha256"] and
            raw["resolved_sha256"] == admission["resolved"]["sha256"],
            "raw physical firmware/config identity mismatch")
    require(raw["admission_sha256"] == canonical_digest(admission),
            "raw physical evidence is not bound to admitted station/budget")
    require(isinstance(raw["operations"], list) and
            [operation.get("name") for operation in raw["operations"]] ==
            operation_names(admission),
            "complete physical operation sequence required")
    for operation in raw["operations"]:
        fields(operation, {"name", "status", "exit_code", "raw"})
        require(operation["status"] == "passed" and type(operation["exit_code"]) is int
                and operation["exit_code"] == 0,
                "failed/skipped physical operation")
        if not image:
            verify_file_identity(operation["raw"])
    if image:
        smoke.replay(raw, admission, now=now, maximum_age_s=maximum_age_s)
    require(isinstance(raw["tests"], list) and bool(raw["tests"]),
            "empty physical test evidence rejected")
    ids = []
    for test in raw["tests"]:
        fields(test, {"name", "status", "executed_cases", "raw"})
        identifier(test["name"], "physical test")
        require(test["status"] == "passed" and type(test["executed_cases"]) is int
                and test["executed_cases"] > 0, "zero/skipped/failed physical test")
        verify_file_identity(test["raw"])
        ids.append(test["name"])
    require(len(ids) == len(set(ids)) and set(ids) == set(admission["required_tests"]),
            "physical required test enumeration differs from admission")
    if image:
        smoke.validate_test_sources(raw)
    require(isinstance(raw["metrics"], dict) and
            set(raw["metrics"]) == set(admission["budgets"]),
            "physical measurement enumeration differs from budgets")
    for name, metric in raw["metrics"].items():
        fields(metric, {"value", "unit", "raw"})
        budget = admission["budgets"][name]
        require(type(metric["value"]) in (int, float) and
                0 <= metric["value"] <= 2 ** 64 - 1 and
                math.isfinite(metric["value"]) and
                budget.get("minimum", 0) <= metric["value"] <=
                budget["maximum"] and metric["unit"] == budget["unit"],
                "physical measurement budget failed: " + name)
        verify_file_identity(metric["raw"])
    if image:
        smoke.validate_metric_sources(raw)
    return {"status": "passed", "physical_status": "qualified_for_recorded_scope",
            "executed_tests": len(ids)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("station", "fixture", "elf", "resolved", "resources", "report"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--raw-evidence", type=Path)
    args = parser.parse_args()
    protected = {getattr(args, key).resolve() for key in
                 ("station", "fixture", "elf", "resolved", "resources")}
    if (args.report.resolve() in protected or args.report.exists() or
            args.report.is_symlink()):
        parser.exit(1, "admission report requires a fresh output path\n")
    try:
        report = admit(args.station, args.fixture, args.elf, args.resolved, args.resources)
        if args.raw_evidence:
            report["physical_validation"] = validate_raw(load_json(args.raw_evidence), report)
            report["raw_evidence"] = file_identity(args.raw_evidence)
    except (EvidenceError, OSError, KeyError, TypeError) as error:
        report = {"schema_version": 1, "kind": "hil_admission", "status": "failed",
                  "physical_status": "not_executed", "failure": str(error)}
    atomic_json(args.report, report)
    print("HIL admission: " + report["status"] + "; equipment not operated")
    return 0 if report["status"] == "ready" else 1


if __name__ == "__main__":
    raise SystemExit(main())
