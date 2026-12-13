"""Validate shared timestamps and artifact paths in offline HIL records."""

from datetime import datetime
from pathlib import Path

from tools.evidence.common import EvidenceError


def require(condition: bool, message: str) -> None:
    if not condition:
        raise EvidenceError(message)


def check_freshness(raw: dict, maximum_age_s: int, now: datetime) -> None:
    require(type(maximum_age_s) is int and maximum_age_s > 0,
            "positive measurement freshness limit required")
    require(now.tzinfo is not None, "measurement current time needs UTC offset")
    try:
        require(isinstance(raw["started_utc"], str) and
                isinstance(raw["finished_utc"], str),
                "measurement timestamp strings required")
        started = datetime.fromisoformat(
            raw["started_utc"].replace("Z", "+00:00"))
        finished = datetime.fromisoformat(
            raw["finished_utc"].replace("Z", "+00:00"))
    except (ValueError, TypeError) as error:
        raise EvidenceError("invalid measurement timestamps") from error
    require(started.tzinfo is not None and finished.tzinfo is not None and
            started <= finished <= now and
            (now - started).total_seconds() <= maximum_age_s,
            "measurement report stale or future-dated")


def identity_paths(value) -> set[Path]:
    """Protect retained evidence and tool inputs, including nested paths."""
    paths = set()
    if isinstance(value, dict):
        if {"path", "sha256", "size"}.issubset(value):
            require(isinstance(value["path"], str),
                    "identity path must be a string")
            paths.add(Path(value["path"]).resolve())
        for child in value.values():
            paths.update(identity_paths(child))
    elif isinstance(value, list):
        for child in value:
            paths.update(identity_paths(child))
    return paths
