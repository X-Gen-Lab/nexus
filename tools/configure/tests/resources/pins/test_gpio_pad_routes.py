"""An opt-in GPIO projection uses declared package coordinates and selectors."""
import unittest
from types import SimpleNamespace

from tools.configure import dependencies, gpio_pad_routes
from tools.configure.pinmux import FixedRoutePinMuxPolicy


class PadRouteFacts(unittest.TestCase):
    def setUp(self):
        self.provider = SimpleNamespace(
            PAD_FACTS={"SENSE": {"registers": "PORT_Q", "port_index": 6, "number": 9}},
            PINMUX_POLICY=FixedRoutePinMuxPolicy())
        self.soc = {"variants": {"CHIP": {"pins": ["SENSE"], "device": "profile"}},
                    "controllers": {"PORT_Q": {"kind": "gpio", "pins": ["SENSE"],
                                              "modes": ["input"]}}}
        self.policy = {"modes": ["input", "output"], "pinmux": {},
                       "exclude": [], "source": "verified pin table"}

    def test_sdk_contains_the_route_expander(self):
        self.assertIn("tools/configure/gpio_pad_routes.py",
                      dependencies.source_names("platform", "gd32f4xx", sdk=True))

    def test_projected_gpio_uses_bank_coordinates_and_only_available_direction(self):
        route, = gpio_pad_routes.expand(self.policy, self.soc, "CHIP", self.provider)
        self.assertEqual(route["id"], "pad-sense")
        self.assertEqual(route["modes"], ["input"])
        self.assertEqual(route["controller"], "PORT_Q")
        self.assertEqual(route["pins"], [{"pin": "SENSE", "function": "gpio"}])

    def test_foreign_selectors_malformed_exclusions_and_null_are_rejected(self):
        for policy in (None, dict(self.policy, pinmux={"af": 0}),
                       dict(self.policy, exclude=[{"pins": [{}], "reason": "bad coordinates"}]),
                       dict(self.policy, exclude=[{"pins": ["SENSE"], "reason": "bad SKU",
                                                  "devices": ["wrong"]}])):
            with self.subTest(policy=policy), self.assertRaises(ValueError):
                gpio_pad_routes.expand(policy, self.soc, "CHIP", self.provider)
