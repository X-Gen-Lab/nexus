"""Recheck raw station smoke observations both at capture and on replay."""

import hashlib
from pathlib import Path

from tools.evidence.common import (
    EvidenceError, fields, load_json, verify_file_identity,
)
from tools.evidence.identity import canonical_digest
from tools.measurement.elf import Elf32, binary_from_elf, image_window
from tools.measurement.resources import resolved_float_abi


def load_image(path: Path, resolved: dict) -> dict:
    """The station writes and reads the contiguous BIN including gap fill."""
    window = image_window(resolved)
    origin = window["origin"]
    elf = Elf32(path.read_bytes(), float_abi=resolved_float_abi(resolved))
    data = binary_from_elf(elf, origin, origin + window["size"])
    return {"origin": origin, "size": len(data),
            "sha256": hashlib.sha256(data).hexdigest()}


def _gpio(facts, admission):
    led = admission["status_gpio"]
    idle_high = not led["active_high"]
    if facts.get("pin") != led["pin"] or facts.get("idle_high") is not idle_high:
        raise EvidenceError("wrong heartbeat pin or inactive level")
    edges = facts.get("edge_us")
    if (not isinstance(edges, list) or not 5 <= len(edges) <= 100000 or
            any(type(edge) is not int or not 0 <= edge < 2 ** 64 for edge in edges)):
        raise EvidenceError("at least two full heartbeat periods required")
    for previous, current in zip(edges, edges[1:]):
        if abs(current - previous - 500000) > admission["heartbeat_tolerance_us"]:
            raise EvidenceError("heartbeat interval outside reviewed budget")
    verify_file_identity(facts["trace"])


def _serial(facts, station):
    serial = station["serial"]
    if (not serial or facts.get("status") != "captured" or
            facts.get("electrical_mode") != serial["electrical_mode"] or
            facts.get("serial_path") != serial["path"]):
        raise EvidenceError("wrong serial observation route")
    verify_file_identity(facts["events"])
    tx = verify_file_identity(facts["tx"])
    rx = verify_file_identity(facts["rx"])
    if (tx.samefile(rx) or facts["tx"]["size"] != 32 or
            facts["tx"]["sha256"] != facts["rx"]["sha256"]):
        raise EvidenceError("distinct matching 32-byte TX and RX streams required")


def observation(path: Path, name: str, session: str, admission: dict) -> None:
    record = load_json(path)
    fields(record, {"schema_version", "kind", "operation", "session",
                    "observations"})
    if (type(record["schema_version"]) is not int or record["schema_version"] != 1
            or record["kind"] != "hil_adapter_observation" or
            record["operation"] != name or record["session"] != session):
        raise EvidenceError("adapter observation is stale or not bound to this operation")
    facts = record["observations"]
    if not isinstance(facts, dict) or not facts:
        raise EvidenceError("nonempty raw instrument observations required")
    station = load_json(verify_file_identity(admission["station"]))
    if name == "identify":
        for key in ("part", "chip_uid"):
            if facts.get(key) != admission[key]:
                raise EvidenceError("observed target identity mismatch: " + key)
        if facts.get("probe_serial") != station["probe"]["serial"]:
            raise EvidenceError("observed probe serial mismatch")
    if "image" not in admission:
        return
    if facts.get("admission_sha256") != canonical_digest(admission):
        raise EvidenceError("observation belongs to a different admission")
    if name == "identify":
        if facts.get("pcb_revision") != station["pcb_revision"]:
            raise EvidenceError("observed PCB revision mismatch")
        verify_file_identity(facts["trace"])
    elif name == "flash":
        if facts.get("elf_sha256") != admission["elf"]["sha256"]:
            raise EvidenceError("programming record refers to a different ELF")
        verify_file_identity(facts["trace"])
    elif name == "verify_flash":
        expected = admission["load_image"]
        readback = facts["readback"]
        verify_file_identity(readback)
        if (type(facts.get("origin")) is not int or
                facts["origin"] != expected["origin"] or
                any(readback[key] != expected[key] for key in ("size", "sha256"))):
            raise EvidenceError("flash readback differs from admitted image")
    elif name == "reset":
        verify_file_identity(facts["trace"])
    elif name == "gpio":
        _gpio(facts, admission)
    elif name == "serial":
        _serial(facts, station)
    elif name == "cleanup" and facts.get("outputs_disconnected") is not True:
        raise EvidenceError("safe cleanup confirmation required")


def replay(raw: dict, admission: dict, *, now=None, maximum_age_s=86400) -> None:
    """Keep raw reports attached to observations from the exact same attempt."""
    from datetime import datetime, timezone
    from tools.hil.acquire import replay_capture
    capture, _ = replay_capture(raw["capture"], admission,
                                now or datetime.now(timezone.utc), maximum_age_s)
    if (any(raw[key] != capture[key] for key in ("started_utc", "finished_utc"))
            or len(capture["operations"]) != len(raw["operations"])):
        raise EvidenceError("completed acquisition matching this smoke attempt required")
    for step, operation in zip(capture["operations"], raw["operations"]):
        if (step["name"] != operation["name"] or
                step["observation"] != operation["raw"]):
            raise EvidenceError("raw operation differs from capture")


def validate_test_sources(raw: dict) -> None:
    """A passing test must cite the corresponding captured observation."""
    observations = {step["name"]: step["raw"] for step in raw["operations"]}
    sources = {"probe_identity": "identify", "flash_readback": "verify_flash",
               "reset": "reset", "gpio_level": "gpio", "uart_echo": "serial"}
    for test in raw["tests"]:
        if test["raw"] != observations[sources[test["name"]]]:
            raise EvidenceError("physical test cites an unrelated observation")


def validate_metric_sources(raw: dict) -> None:
    """Only cite observations and named samples from the replayed attempt."""
    from tools.hil.measure import METRICS

    if set(raw["metrics"]) & METRICS.keys():
        raise EvidenceError("independent measurement metrics require measure.py")
    observed = {}
    reserved = {"identity_mismatches", "flash_readback_bytes",
                "gpio_edges", "uart_echo_bytes"}
    for step in raw["operations"]:
        source = step["raw"]
        facts = load_json(verify_file_identity(source))["observations"]
        # Replay already compared every identity, image byte, edge and stream.
        if step["name"] == "identify":
            observed["identity_mismatches"] = (0, "count", source)
        elif step["name"] == "verify_flash":
            observed["flash_readback_bytes"] = (facts["readback"]["size"], "bytes", source)
        elif step["name"] == "gpio":
            observed["gpio_edges"] = (len(facts["edge_us"]), "count", source)
        elif step["name"] == "serial":
            observed["uart_echo_bytes"] = (facts["rx"]["size"], "bytes", source)
        samples = facts.get("metrics", {})
        if not isinstance(samples, dict):
            raise EvidenceError("observation metric map required")
        for name, sample in samples.items():
            if name in reserved or name in observed:
                raise EvidenceError("duplicate or reserved observation metric")
            fields(sample, {"value", "unit"}, {"raw"})
            if type(sample["value"]) not in (int, float):
                raise EvidenceError("numeric observation metric required")
            observed[name] = (sample["value"], sample["unit"], sample.get("raw", source))
    for name, metric in raw["metrics"].items():
        if observed.get(name) != (metric["value"], metric["unit"], metric["raw"]):
            raise EvidenceError("metric differs from captured observation: " + name)
