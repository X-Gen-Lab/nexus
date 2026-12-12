"""Bind reported smoke tests and metrics to a replayed acquisition."""

from datetime import datetime, timezone

from tools.evidence.common import EvidenceError, fields, load_json, verify_file_identity
from tools.hil.capture import replay_capture
from tools.hil.metrics import METRICS
from tools.hil.observations import load_image, observation


def replay(raw: dict, admission: dict, *, now=None, maximum_age_s=86400) -> None:
    """Keep raw reports attached to observations from the exact same attempt."""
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
