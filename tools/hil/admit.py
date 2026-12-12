#!/usr/bin/env python3
"""Offline HIL admission and raw-evidence validation; never operate equipment."""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import math
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.configure.uart_formats import DEFAULT as UART_DEFAULT_FRAME
from tools.evidence.common import (EvidenceError, atomic_json, digest, fields,
    file_identity, identifier, load_json, reject_secret_fields, sha256_value,
    verify_file_identity)
from tools.evidence.identity import canonical_digest, check_identity, resolved_identity
from tools.hil import smoke
from tools.measurement.resources import measure


GD32_EVAL = ("gd32f403z-eval", "GD32F403ZET6")
GD32_LIANGSHAN = ("gd32f470-liangshan", "GD32F470ZGT6")

MAINTAINED_BOARD_TARGETS = (
    GD32_EVAL, GD32_LIANGSHAN,
    ("stm32f407zg-qiming-v31", "STM32F407ZGT6"),
    ("stm32f407ve-sky-qingchun", "STM32F407VET6"),
    ("stm32f407zg-qiming-core", "STM32F407ZGT6"),
    ("stm32f407zg-qiming-v41", "STM32F407ZGT6"),
    ("stm32f103rb-nucleo", "STM32F103RBT6"),
)

# Ordinary fixtures for these Boards are strictly for offline preparation.
# A separate maintained image profile requires station-specific review.
SOFTWARE_REFERENCE_BOARD_TARGETS = (
    GD32_EVAL, GD32_LIANGSHAN,
    ("stm32f407zg-qiming-core", "STM32F407ZGT6"),
    ("stm32f407zg-qiming-v41", "STM32F407ZGT6"),
    ("stm32f103rb-nucleo", "STM32F103RBT6"),
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise EvidenceError(message)


IMAGES = Path(__file__).resolve().parent / "fixtures/images"
IMAGE_NAMES = {"nucleo_f103rb", "qiming_f407_v31", "eval_f403_led",
               "eval_f403_com0", "liangshan_f470"}
PROBE_OPERATIONS = ("identify", "flash", "verify_flash", "reset")


def operation_names(admission: dict) -> list[str]:
    """Capture each selected observable, including GPIO-only images."""
    checks = admission.get("required_tests", ["uart_echo"])
    return [*PROBE_OPERATIONS,
            *(["gpio"] if "gpio_level" in checks else []),
            *(["serial"] if "uart_echo" in checks else []), "cleanup"]


def _maintained_image(fixture: dict) -> bool:
    """Changing a reference scope or rehashing a local edit grants no access."""
    if fixture.get("scope") != "image_profile":
        return False
    name = identifier(fixture.get("image"), "image profile")
    path = IMAGES / (name + ".json")
    require(name in IMAGE_NAMES and path.is_file() and canonical_digest(fixture) ==
            canonical_digest(load_json(path)), "unknown or altered image profile")
    return True


def validate_fixture(fixture: dict) -> None:
    require(isinstance(fixture, dict), "fixture object required")
    image = _maintained_image(fixture)
    extra = {"image", "assembly", "wiring"} if image else set()
    fields(fixture, {"schema_version", "kind", "board", "part", "transport",
        "probe_interfaces", "serial", "required_tests", "physical_status",
        "pending_qualification"} | extra, {"scope", "status_gpio"})
    require(type(fixture["schema_version"]) is int and fixture["schema_version"] == 1 and
            fixture["kind"] == "hil_fixture", "unsupported HIL fixture")
    for key in ("board", "part"):
        identifier(fixture[key], key)
    require(fixture["transport"] == "swd", "only reviewed SWD transport")
    require(fixture["physical_status"] == "not_executed",
            "fixture template cannot establish physical qualification")
    if not image and "scope" in fixture:
        require(fixture["scope"] == "software_reference",
                "unknown preparation fixture scope")
    target = fixture["board"], fixture["part"]
    if any(target[0] == board for board, _ in MAINTAINED_BOARD_TARGETS):
        require(target in MAINTAINED_BOARD_TARGETS,
                "maintained Board/part identity required")
    else:
        require(target[1] in {part for board, part in MAINTAINED_BOARD_TARGETS
                if (board, part) not in SOFTWARE_REFERENCE_BOARD_TARGETS},
                "maintained part identity required")
    if not image and target in SOFTWARE_REFERENCE_BOARD_TARGETS:
        require(fixture.get("scope") == "software_reference",
                "target currently has only a software-reference HIL fixture")
    com0 = image and target == GD32_EVAL and fixture["image"] == "eval_f403_com0"
    if image:
        require(target in MAINTAINED_BOARD_TARGETS and
                ("status_gpio" in fixture) != com0, "invalid image target or LED")
    elif target in (GD32_EVAL, GD32_LIANGSHAN):
        require("status_gpio" in fixture, "reviewed GD32 LED wiring required")
    if "status_gpio" in fixture:
        status = fixture["status_gpio"]
        fields(status, {"pin", "controller", "active_high"})
        identifier(status["pin"], "status LED pin")
        identifier(status["controller"], "status LED controller")
        require(type(status["active_high"]) is bool, "status LED polarity required")
    led_only = target == GD32_EVAL and not com0
    checks = ["probe_identity", "flash_readback", "reset"]
    if led_only or (image and "status_gpio" in fixture):
        checks.append("gpio_level")
    if led_only:
        require(fixture["serial"] is None, "GPIO-only reference has no serial path")
    else:
        checks.append("uart_echo")
    require(fixture["required_tests"] == checks,
            "required physical checks cannot be weakened")
    require(isinstance(fixture["probe_interfaces"], list) and
            bool(fixture["probe_interfaces"]), "probe interface list empty")
    for interface in fixture["probe_interfaces"]:
        identifier(interface, "probe interface")
    require(len(fixture["probe_interfaces"]) == len(set(fixture["probe_interfaces"])),
            "duplicate probe interface")
    if not led_only:
        fields(fixture["serial"], {"controller", "tx", "rx", "baudrate",
                                  "electrical_mode"})
        require(fixture["serial"]["electrical_mode"] == ("rs232" if com0 else "ttl_3v3"),
                "fixture serial electrical mode unsupported")
        for key in ("controller", "tx", "rx"):
            identifier(fixture["serial"][key], "fixture serial " + key)
        require(type(fixture["serial"]["baudrate"]) is int and
                fixture["serial"]["baudrate"] == 115200,
                "fixture console baud must be reviewed 115200")
    pending = fixture["pending_qualification"]
    require(isinstance(pending, list) and bool(pending),
            "pending physical scope must be explicit")
    names = set()
    for case in pending:
        fields(case, {"id", "fixture", "budget", "unit"})
        identifier(case["id"], "pending physical case")
        identifier(case["unit"], "pending physical unit")
        require(isinstance(case["fixture"], str) and bool(case["fixture"].strip()),
                "pending physical fixture description required")
        require(case["id"] not in names, "duplicate pending physical case")
        names.add(case["id"])
        maximum = case["budget"]
        require(maximum is None or (type(maximum) in (int, float) and
                0 <= maximum <= 2 ** 64 - 1 and math.isfinite(maximum)),
                "invalid pending physical measurement budget")


def _image_review(station: dict, fixture: dict) -> dict:
    """Check review consistency and retained bytes, never attest authorship."""
    review = load_json(verify_file_identity(station["image_review"]))
    timing = {"heartbeat_tolerance_us"} if "status_gpio" in fixture else set()
    fields(review, timing | {"schema_version", "kind", "operator", "reviewer",
                    "station_sha256", "fixture_sha256", "elf_sha256",
                    "resolved_sha256", "pcb_revision", "marking",
                    "wiring", "inspection"})
    require(type(review["schema_version"]) is int and review["schema_version"] == 1
            and review["kind"] == "hil_image_review", "image review required")
    for person in ("operator", "reviewer"):
        identifier(review[person], person)
    require(review["operator"].casefold() != review["reviewer"].casefold(),
            "independent station wiring review required")
    require(station["pcb_revision"].casefold() not in
            {"unknown", "unspecified", "none", "null", "tbd", "unverified"} and
            review["pcb_revision"] == station["pcb_revision"] and
            review["marking"] == fixture["part"] and
            review["wiring"] == fixture["wiring"],
            "reviewed PCB revision, marking and wiring required")
    require(re.fullmatch(r"[0-9a-f]{24}", station["chip_uid"]) is not None and
            station["chip_uid"] not in {"0" * 24, "f" * 24},
            "observed 96-bit chip UID required")
    observed = {key: value for key, value in station.items() if key != "image_review"}
    require(review["station_sha256"] == canonical_digest(observed) and
            review["fixture_sha256"] == canonical_digest(fixture),
            "reviewed station or fixture changed")
    if timing:
        tolerance = review["heartbeat_tolerance_us"]
        require(type(tolerance) is int and 0 < tolerance < 500000,
                "reviewed heartbeat edge tolerance required")
    verify_file_identity(review["inspection"])
    sha256_value(review["elf_sha256"])
    sha256_value(review["resolved_sha256"])
    return review


def validate_station(station: dict, fixture: dict) -> dict | None:
    validate_fixture(fixture)
    require(fixture.get("scope") != "software_reference",
            "software-reference fixture cannot admit a physical station")
    reject_secret_fields(station)
    image = fixture.get("scope") == "image_profile"
    fields(station, {"schema_version", "kind", "station_id", "board",
        "part", "pcb_revision", "chip_uid", "probe", "serial", "power",
        "outputs_disconnected", "budgets"} | ({"image_review"} if image else set()))
    require(type(station["schema_version"]) is int and station["schema_version"] == 1
            and station["kind"] == "hil_station",
            "physical station description required")
    for key in ("station_id", "board", "part", "pcb_revision", "chip_uid"):
        identifier(station[key], key)
    require(station["board"] == fixture["board"] and
            station["part"] == fixture["part"], "station Board/part mismatch")
    require(station["outputs_disconnected"] is True,
            "safe product-output disconnect must be recorded")
    fields(station["probe"], {"serial", "interface", "transport", "tool",
                             "interface_config", "target_config"})
    identifier(station["probe"]["serial"], "observed probe serial")
    require(station["probe"]["interface"] in fixture["probe_interfaces"] and
            station["probe"]["transport"] == fixture["transport"],
            "probe interface/transport differs from fixture")
    for key in ("tool", "interface_config", "target_config"):
        verify_file_identity(station["probe"][key])
    if fixture["serial"] is None:
        require(station["serial"] is None, "GPIO-only image cannot use serial")
    else:
        _validate_serial(station, fixture)
    fields(station["power"], {"source", "voltage_mv"})
    identifier(station["power"]["source"], "power source")
    require(type(station["power"]["voltage_mv"]) is int and
            2700 <= station["power"]["voltage_mv"] <= 3600,
            "record observed supply within 2.7..3.6V")
    require(isinstance(station["budgets"], dict) and bool(station["budgets"]),
            "reviewed physical measurement budgets required")
    for name, budget in station["budgets"].items():
        identifier(name, "physical metric")
        fields(budget, {"maximum", "unit"}, {"minimum"})
        identifier(budget["unit"], "measurement unit")
        require(type(budget["maximum"]) in (int, float) and
                0 <= budget["maximum"] <= 2 ** 64 - 1 and
                math.isfinite(budget["maximum"]),
                "invalid physical measurement budget")
        minimum = budget.get("minimum", 0)
        require(type(minimum) in (int, float) and
                0 <= minimum <= budget["maximum"] and math.isfinite(minimum),
                "invalid physical measurement lower bound")
    return _image_review(station, fixture) if image else None


def _validate_serial(station: dict, fixture: dict) -> None:
    fields(station["serial"], {"path", "baudrate", "electrical_mode",
                              "wiring_checked", "ground_connected"})
    path = station["serial"]["path"]
    require(isinstance(path, str) and "\x00" not in path and
            Path(path).parent == Path("/dev/serial/by-id") and
            str(Path(path)) == path and Path(path).name != "..",
            "stable observed serial identity required")
    for key in ("baudrate", "electrical_mode"):
        require(station["serial"][key] == fixture["serial"][key],
                "serial configuration differs from fixture")
    require(station["serial"]["wiring_checked"] is True and
            station["serial"]["ground_connected"] is True,
            "serial wiring/ground inspection required")


def validate_console(fixture: dict, resolved: dict) -> None:
    """Check each electrical observation against the selected board routes."""
    require(resolved["board"] == fixture["board"] and
            resolved["part"] == fixture["part"], "fixture/build Board mismatch")
    controllers = resolved.get("controllers", [])
    image = fixture.get("scope") == "image_profile"
    if image:
        assembly = fixture["assembly"]
        selected = [item for item in resolved.get("inputs", [])
                    if item["path"].endswith(".toml")]
        require(resolved.get("schema_version") == 2 and
                resolved["backend"] == "baremetal" and
                selected == [{"path": assembly, "sha256": digest(
                    Path(__file__).resolve().parents[2] / assembly)}],
                "image profile requires its exact assembly")
        expected = int("status_gpio" in fixture) + int(fixture["serial"] is not None)
        require(len(controllers) == expected,
                "unexpected image controller selection")
        if (fixture["board"], fixture["part"]) == GD32_EVAL and fixture["serial"]:
            require(resolved.get("hardware", {}).get("selected") ==
                    {"jp5_jp6": "com0-rs232"},
                    "COM0 requires JP5/JP6 on the MAX3232 route")
    if "status_gpio" in fixture:
        status = fixture["status_gpio"]
        matches = [item for item in controllers
                   if item.get("kind") == "gpio" and item.get("mode") == "output" and
                   item.get("controller") == status["controller"] and
                   item.get("active_high") is status["active_high"] and
                   [pad["pin"] for pad in item["pins"]] == [status["pin"]]]
        require(len(matches) == 1, "fixture LED differs from resolved GPIO output")
    if fixture["serial"] is None:
        require(not any(item.get("kind") == "uart" for item in controllers),
                "GPIO-only fixture cannot prepare UART observations")
        return
    consoles = [controller for controller in controllers if
                controller.get("kind") == "uart" and
                controller.get("controller") == fixture["serial"]["controller"]]
    require(len(consoles) == 1, "UART smoke requires exactly one selected fixture console")
    console = consoles[0]
    if image or (fixture["board"], fixture["part"]) == GD32_LIANGSHAN:
        capacity = console.get("rx_capacity")
        require(console.get("mode") == "irq-byte-event" and
                console.get("rx_profile") == "events" and
                type(capacity) is int and capacity >= 32,
                "Image echo requires IRQ byte events and room for the 32-byte challenge")
    require(console.get("mode") != "irq-words" and
            console.get("frame", UART_DEFAULT_FRAME) == UART_DEFAULT_FRAME,
            "UART smoke requires an 8N1 byte console without flow control")
    pins = {pin["function"]: pin["pin"] for pin in console["pins"]}
    require(pins.get("tx") == fixture["serial"]["tx"] and
            pins.get("rx") == fixture["serial"]["rx"] and
            console["baud"] == fixture["serial"]["baudrate"],
            "fixture console pins/baud differ from resolved route")


def admit(station_path: Path, fixture_path: Path, elf_path: Path,
          resolved_path: Path, resources_path: Path) -> dict:
    fixture, station = load_json(fixture_path), load_json(station_path)
    review = validate_station(station, fixture)
    resolved, config = resolved_identity(resolved_path)
    validate_console(fixture, resolved)
    resources = load_json(resources_path)
    require(resources.get("kind") == "elf_resource_budget" and
            resources.get("status") == "passed", "passing ELF budget required")
    extra = {}
    if review:
        require(review["elf_sha256"] == digest(elf_path) and
                review["resolved_sha256"] == config["sha256"],
                "image review does not match ELF or resolved configuration")
        extra = {"image": fixture["image"], "pcb_revision": station["pcb_revision"],
                 "load_image": smoke.load_image(elf_path, resolved)}
        if "status_gpio" in fixture:
            extra.update(status_gpio=fixture["status_gpio"],
                         heartbeat_tolerance_us=review["heartbeat_tolerance_us"])
    check_identity(resources["elf"], elf_path)
    check_identity(resources["resolved"], resolved_path)
    verify_file_identity(resources["budget"])
    recomputed = measure(elf_path, resolved_path, Path(resources["budget"]["path"]))
    require(recomputed == resources, "resource report is stale or inconsistent")
    return {"schema_version": 1, "kind": "hil_admission", "status": "ready",
            "physical_status": "not_executed", "station": file_identity(station_path),
            "fixture": file_identity(fixture_path), "elf": file_identity(elf_path),
            "resolved": config, "resources": file_identity(resources_path),
            "board": fixture["board"], "part": fixture["part"],
            "station_id": station["station_id"], "chip_uid": station["chip_uid"],
            "required_tests": fixture["required_tests"],
            "budgets": station["budgets"],
            "pending_qualification": fixture["pending_qualification"], **extra}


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
