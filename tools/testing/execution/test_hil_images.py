"""Profile and station fault injection with synthetic records, never equipment."""

import copy
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from tools.evidence.common import (
    EvidenceError, atomic_json, file_identity, load_json,
)
from tools.evidence.identity import canonical_digest
from tools.hil import admit


IMAGES = Path(__file__).resolve().parents[2] / "hil/fixtures/images"


def station_inputs(root, profile, elf, resolved):
    """Synthetic inspection records for validator tests only."""
    evidence = root / "synthetic.txt"
    evidence.write_text("No physical observation or approval. Test inputs only.\n")
    identity = file_identity(evidence)
    station = {
        "schema_version": 1, "kind": "hil_station", "station_id": "synthetic",
        "board": profile["board"], "part": profile["part"],
        "pcb_revision": "TEST.R1", "chip_uid": "abcdef0123456789abcdef01",
        "outputs_disconnected": True, "serial": None,
        "probe": {
            "serial": "synthetic-probe", "transport": "swd",
            "interface": profile["probe_interfaces"][0],
            "tool": identity, "interface_config": identity,
            "target_config": identity,
        },
        "power": {"source": "test-supply", "voltage_mv": 3300},
        "budgets": {"identity_mismatches": {"maximum": 0, "unit": "count"},
                    "startup_samples": {"minimum": 1, "maximum": 10, "unit": "count"}},
    }
    if profile["serial"] is not None:
        station["serial"] = {
            "path": "/dev/serial/by-id/synthetic", "baudrate": 115200,
            "electrical_mode": profile["serial"]["electrical_mode"],
            "wiring_checked": True, "ground_connected": True,
        }
    review = {
        "schema_version": 1, "kind": "hil_image_review",
        "operator": "synthetic-inspector", "reviewer": "synthetic-reviewer",
        "station_sha256": canonical_digest(station),
        "fixture_sha256": canonical_digest(profile),
        "elf_sha256": elf, "resolved_sha256": resolved,
        "pcb_revision": station["pcb_revision"], "marking": station["part"],
        "wiring": copy.deepcopy(profile["wiring"]), "inspection": identity,
    }
    if "status_gpio" in profile:
        review["heartbeat_tolerance_us"] = 500
    review_path = root / "review.json"
    atomic_json(review_path, review)
    station["image_review"] = file_identity(review_path)
    return station, review


class ImageAdmissionTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.profile = load_json(IMAGES / "eval_f403_com0.json")
        self.station, self.review = station_inputs(
            self.root, self.profile, "a" * 64, "b" * 64)

    def validate(self):
        admit.validate_station(self.station, self.profile)

    def test_separate_images_require_distinct_inspections(self):
        names = {path.stem for path in IMAGES.glob("*.json")}
        self.assertEqual(names, {
            "nucleo_f103rb", "qiming_f407_v31", "eval_f403_com0",
            "eval_f403_led", "liangshan_f470",
        })
        for name in names:
            with self.subTest(image=name):
                profile = load_json(IMAGES / (name + ".json"))
                self.assertEqual(profile["image"], name)
                self.assertEqual(profile["physical_status"], "not_executed")
                station, _ = station_inputs(
                    self.root, profile, "a" * 64, "b" * 64)
                admit.validate_station(station, profile)
                station.pop("image_review")
                with self.assertRaises(EvidenceError):
                    admit.validate_station(station, profile)

    def test_observed_jumpers_marking_and_independent_review_required(self):
        self.validate()
        for key, value in (
                ("wiring", dict(self.review["wiring"], JP5="2-3")),
                ("marking", "GD32F450ZGT6"), ("pcb_revision", "other"),
                ("reviewer", self.review["operator"]),
                ("station_sha256", "0" * 64), ("fixture_sha256", "0" * 64)):
            with self.subTest(field=key), self.assertRaises(EvidenceError):
                path = self.root / "review.json"
                atomic_json(path, {**self.review, key: value})
                self.station["image_review"] = file_identity(path)
                self.validate()

    def test_changed_inspection_or_station_invalidates_review(self):
        self.validate()
        for key, value in (("chip_uid", "1" * 24), ("pcb_revision", "R2"),
                           ("serial", {**self.station["serial"],
                                       "electrical_mode": "ttl_3v3"})):
            station = {**self.station, key: value}
            with self.subTest(field=key), self.assertRaises(EvidenceError):
                admit.validate_station(station, self.profile)
        (self.root / "synthetic.txt").write_text("replaced")
        with self.assertRaises(EvidenceError):
            self.validate()

    def test_reviewed_serial_path_must_be_one_device_identity(self):
        for path in ("/dev/serial/by-id/../tty0", "/dev/serial/by-id/device/child"):
            self.station["serial"]["path"] = path
            base = {k: v for k, v in self.station.items() if k != "image_review"}
            self.review["station_sha256"] = canonical_digest(base)
            review_path = self.root / "review.json"
            atomic_json(review_path, self.review)
            self.station["image_review"] = file_identity(review_path)
            with self.subTest(path=path), self.assertRaises(EvidenceError):
                self.validate()

    def test_invalid_admission_preserves_retained_raw_report(self):
        raw = self.root / "retained.json"
        atomic_json(raw, {"synthetic": "keep this record"})
        original = raw.read_bytes()
        argv = ["admit.py", "--report", str(raw), "--raw-evidence", str(raw)]
        for key in ("fixture", "station", "elf", "resolved", "resources"):
            argv.extend(["--" + key, str(self.root / key)])
        with patch("sys.argv", argv), self.assertRaises(SystemExit):
            admit.main()
        self.assertEqual(raw.read_bytes(), original)

    def test_com0_is_not_a_ttl_or_gpio_image(self):
        self.validate()
        for field, value in (
                ("serial", {**self.profile["serial"], "electrical_mode": "ttl_3v3"}),
                ("image", "eval_f403_led"), ("board", "other"),
                ("required_tests", ["probe_identity"]), ("assembly", "other.toml")):
            with self.subTest(field=field), self.assertRaises(EvidenceError):
                admit.validate_fixture({**self.profile, field: value})
        led = load_json(IMAGES / "eval_f403_led.json")
        with self.assertRaises(EvidenceError):
            admit.validate_station(self.station, led)

    def test_plain_reference_cannot_be_relabelled(self):
        for name in ("gd32f403z_eval", "gd32f470_liangshan",
                     "stm32f103rb_nucleo"):
            fixture = load_json(IMAGES.parent / (name + ".json"))
            with self.subTest(name=name), self.assertRaises(EvidenceError):
                admit.validate_station(self.station, fixture)
            fixture.update(scope="image_profile", image="eval_f403_com0")
            with self.assertRaises(EvidenceError):
                admit.validate_fixture(fixture)


class ObservationTests(unittest.TestCase):
    """Exercise the same adapter envelope as real acquisition before release."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.profile = load_json(IMAGES / "nucleo_f103rb.json")
        self.station, _ = station_inputs(self.root, self.profile, "a" * 64, "b" * 64)
        station = self.root / "station.json"
        atomic_json(station, self.station)
        self.receipt = self.root / "receipt.json"
        self.trace = self.root / "trace.bin"
        self.trace.write_bytes(b"Fake instrument stream " * 3)
        self.raw = file_identity(self.trace)
        self.admission = {
            "image": self.profile["image"], "station": file_identity(station),
            "status_gpio": self.profile["status_gpio"],
            "heartbeat_tolerance_us": 500,
            "load_image": {"origin": 0x08000000, "sha256": self.raw["sha256"],
                           "size": self.raw["size"]},
        }
        self.session = "a1" * 16

    def observe(self, operation, **facts):
        from tools.hil import acquire
        facts.setdefault("admission_sha256", canonical_digest(self.admission))
        atomic_json(self.receipt, {
            "schema_version": 1, "kind": "hil_adapter_observation",
            "session": self.session, "operation": operation, "observations": facts,
        })
        return acquire._observation(
            self.receipt, {"name": operation}, self.session, self.admission)

    def test_wrong_flash_readback_address_or_bytes_cannot_advance(self):
        facts = {"origin": 0x08000000, "readback": self.raw}
        self.observe("verify_flash", **facts)
        with self.assertRaises(EvidenceError):
            self.observe("verify_flash", **{**facts, "origin": 0})
        self.trace.write_bytes(b"wrong target")
        with self.assertRaises(EvidenceError):
            self.observe("verify_flash", origin=0x08000000,
                         readback=file_identity(self.trace))

    def test_gpio_must_match_image_polarity_and_every_edge_budget(self):
        facts = {"pin": "PA5", "idle_high": False, "trace": self.raw,
                 "edge_us": [1000, 501000, 1001000, 1501000, 2001000]}
        self.observe("gpio", **facts)
        for key, value in (
                ("pin", "PD7"), ("idle_high", True),
                ("edge_us", [0, 500000, 1000000]),
                ("edge_us", [0, 500000, 1000000, 1501000, 2000000]),
                ("admission_sha256", "0" * 64)):
            with self.subTest(key=key), self.assertRaises(EvidenceError):
                self.observe("gpio", **{**facts, key: value})

    def test_echo_requires_both_fresh_streams_and_real_byte_equality(self):
        tx, rx = self.root / "tx.bin", self.root / "rx.bin"
        tx.write_bytes(bytes(range(32)))
        rx.write_bytes(tx.read_bytes())
        facts = {"status": "captured", "electrical_mode": "ttl_3v3",
                 "serial_path": self.station["serial"]["path"],
                 "events": self.raw, "tx": file_identity(tx), "rx": file_identity(rx)}
        self.observe("serial", **facts)
        for bad in (bytes(32), bytes(range(31)), bytes(range(33))):
            rx.write_bytes(bad)
            with self.subTest(bad=bad), self.assertRaises(EvidenceError):
                self.observe("serial", **{**facts, "rx": file_identity(rx)})

    def test_smoke_metric_sources_and_separate_measurement_scope(self):
        from tools.hil import smoke
        self.observe("gpio", pin="PA5", idle_high=False, trace=self.raw,
                     edge_us=[0, 500000, 1000000, 1500000, 2000000])
        record = file_identity(self.receipt)
        sample = {"value": 5, "unit": "count", "raw": record}
        raw = {"operations": [{"name": "gpio", "raw": record}],
               "metrics": {"gpio_edges": sample}}
        smoke.validate_metric_sources(raw)
        for change in ({"unit": "us"}, {"value": 4}, {"raw": self.raw}):
            raw["metrics"]["gpio_edges"] = {**sample, **change}
            with self.subTest(change=change), self.assertRaises(EvidenceError):
                smoke.validate_metric_sources(raw)
        for name, unit in (("irq_latency", "us"), ("power_mean", "W")):
            with self.subTest(name=name), self.assertRaisesRegex(EvidenceError, "measure"):
                self.observe("reset", trace=self.raw,
                             metrics={name: {"unit": unit, "value": 1}})
                record = file_identity(self.receipt)
                smoke.validate_metric_sources({
                    "operations": [{"name": "reset", "raw": record}],
                    "metrics": {name: {"unit": unit, "value": 1, "raw": record}},
                })

    def test_replay_rejects_cross_attempt_and_unrelated_recipe(self):
        from tools.hil import acquire, smoke
        from tools.testing.execution.test_hil_acquire import HilAcquireTests

        station = HilAcquireTests()
        station.setUp()
        self.addCleanup(station.doCleanups)
        capture = acquire.execute_acquisition(
            station.recipe_path, station.admission_path, station.output)
        self.assertEqual(capture["status"], "captured")
        path = station.output / "capture.json"
        operations = capture["operations"]
        raw = {"operations": [{"name": step["name"], "raw": step["observation"]}
                              for step in operations],
               "started_utc": capture["started_utc"],
               "finished_utc": capture["finished_utc"]}

        def replay(**changes):
            atomic_json(path, {**capture, **changes})
            smoke.replay({**raw, "capture": file_identity(path)}, station.admission)

        replay()
        for change in ({"session": "11" * 16}, {"station_quarantined": True}):
            with self.subTest(change=change), self.assertRaises(EvidenceError):
                replay(**change)
        first = operations[0]
        for key, bad in (
                ("exit_code", 1), ("exit_code", False), ("process_started", False),
                ("argv", ["unreviewed"]), ("timed_out", True),
                ("stdout", {**first["stdout"], "sha256": "0" * 64})):
            with self.subTest(field=key), self.assertRaises(EvidenceError):
                replay(operations=[{**first, key: bad}, *operations[1:]])
        station.recipe["operations"][0]["name"] = "reset"
        station.write_recipe()
        with self.assertRaises(EvidenceError):
            replay(recipe=file_identity(station.recipe_path))
