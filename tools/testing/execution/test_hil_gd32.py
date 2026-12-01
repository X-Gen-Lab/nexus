"""Offline GD32 preparation ties each fixture to selected electrical routes."""

import copy
import json
from pathlib import Path
import unittest

from tools.evidence.common import EvidenceError
from tools.hil.admit import validate_fixture, validate_station
from tools.hil.prepare import preparation_plan


ROOT = Path(__file__).resolve().parents[3]


class GD32PreparationTests(unittest.TestCase):
    def fixture(self, name):
        return json.loads((ROOT / "tools/hil/fixtures" / (name + ".json")).read_text())

    def test_both_exact_fixtures_are_offline_only(self):
        for board in ("gd32f403z_eval", "gd32f470_liangshan"):
            with self.subTest(board=board):
                fixture = self.fixture(board)
                validate_fixture(fixture)
                with self.assertRaisesRegex(EvidenceError, "cannot admit"):
                    validate_station({}, fixture)
                fixture.pop("scope")
                with self.assertRaisesRegex(EvidenceError, "software-reference"):
                    validate_fixture(fixture)

    def test_f403_led_only_rejects_ttl_console_and_wrong_led(self):
        fixture = self.fixture("gd32f403z_eval")
        gpio = dict(kind="gpio", id="status", mode="output", controller="GPIOF",
                    active_high=True, pins=[dict(function="output", pin="PF0")])
        resolved = dict(board=fixture["board"], part=fixture["part"], backend="baremetal",
                        controllers=[gpio])
        plan = preparation_plan(fixture, resolved)
        self.assertIsNone(plan["serial"])
        self.assertEqual(plan["status_gpio"]["pin"], "PF0")
        self.assertEqual(plan["physical_status"], "not_executed")
        self.assertNotIn("uart_echo", plan["required_tests"])
        gpio["pins"][0]["pin"] = "PD7"
        with self.assertRaisesRegex(EvidenceError, "LED"):
            preparation_plan(fixture, resolved)
        fixture["serial"] = self.fixture("gd32f470_liangshan")["serial"]
        with self.assertRaisesRegex(EvidenceError, "GPIO-only"):
            validate_fixture(fixture)

    def test_liangshan_console_and_led_are_bound_independently(self):
        fixture = self.fixture("gd32f470_liangshan")
        gpio = dict(kind="gpio", id="status", mode="output", controller="GPIOD",
                    active_high=True, pins=[dict(function="output", pin="PD7")])
        uart = dict(kind="uart", id="console", mode="irq-byte-event", controller="USART0",
                    baud=115200, rx_profile="events", rx_capacity=64, pins=[dict(function="tx", pin="PA9"),
                                      dict(function="rx", pin="PA10")])
        resolved = dict(board=fixture["board"], part=fixture["part"], backend="baremetal",
                        controllers=[gpio, uart])
        plan = preparation_plan(fixture, resolved)
        self.assertEqual(plan["serial"]["electrical_mode"], "ttl_3v3")
        self.assertIn("uart_echo", plan["required_tests"])
        for item, key, value in ((gpio, "active_high", False), (uart, "baud", 9600),
                                 (uart, "mode", "short-poll"),
                                 (uart, "rx_profile", "bytes"), (uart, "rx_capacity", 4)):
            changed = copy.deepcopy(resolved)
            changed["controllers"][resolved["controllers"].index(item)][key] = value
            with self.subTest(key=key), self.assertRaises(EvidenceError):
                preparation_plan(fixture, changed)
