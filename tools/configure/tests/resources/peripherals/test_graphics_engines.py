"""Independent image and display engines with per-signal AF selectors."""
import unittest

from tools.configure.pinmux import NumericPinMuxPolicy
from tools.configure.policies.external_bus import ExternalBusPolicy


def policy(graphics):
    return ExternalBusPolicy.from_validated(
        {"schema_version": 1, "controllers": {}, "endpoints": {}, "graphics": graphics},
        pinmux=NumericPinMuxPolicy(tuple(range(16))))


class GraphicsEngines(unittest.TestCase):
    def test_pinless_polled_image_without_display(self):
        facts = {"image_controller": "IPA", "image_route": "ipa-internal",
                 "image_modes": ["polled-fill-copy"], "memory_producers": []}
        engine = policy(facts)
        route = {"id": "ipa-internal", "controller": "IPA", "kind": "image", "pins": []}
        select = {"mode": "polled-fill-copy", "drain_us": 1000}
        engine.validate_graphics(select, route)
        for extra in ({"irq_priority": 6}, {"mode": "irq-blit"}, {"drain_us": 0}):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                engine.validate_graphics({**select, **extra}, route)
        with self.assertRaises(ValueError):
            policy({**facts, "image_modes": ["unspecified"]})
        with self.assertRaises(ValueError):
            policy({"image_controller": "IPA", "memory_producers": []})

    def test_advanced_image_modes_are_explicit_and_polled(self):
        route = {"id": "ipa-internal", "controller": "IPA", "kind": "image", "pins": []}
        for mode in ("polled-compose", "polled-indexed-l8"):
            with self.subTest(mode=mode):
                graphics = {"image_controller": "IPA", "image_route": "ipa-internal",
                            "image_modes": [mode], "memory_producers": []}
                select = {"mode": mode, "drain_us": 1000}
                policy(graphics).validate_graphics(select, route)
                with self.assertRaises(ValueError):
                    policy({**graphics, "image_modes": ["polled-fill-copy"]}).validate_graphics(select, route)
                with self.assertRaises(ValueError):
                    policy(graphics).validate_graphics({**select, "irq_priority": 6}, route)

    def test_exact_per_signal_alternates_without_image(self):
        facts = {"display_controller": "SCAN", "display_routes": {"rgb": [5, 6, 5]},
                 "alternate": 14, "alternate_overrides": {"rgb": {"r3": 9, "g3": 9, "b4": 9}},
                 "clock_path": ["domains", "pixel", "nominal_hz"], "max_pixel_hz": 32000000,
                 "memory_producers": []}
        engine = policy(facts)
        for invalid in ({"unknown": {"r3": 9}}, {"rgb": {"r0": 9}}, {"rgb": {"r3": 16}}):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                policy({**facts, "alternate_overrides": invalid})
        pins = [{"function": role, "af": facts["alternate_overrides"]["rgb"].get(role, 14)}
                for role in ("clk", "de", "hsync", "vsync", "r3", "r4", "r5", "r6", "r7",
                             "g2", "g3", "g4", "g5", "g6", "g7", "b3", "b4", "b5", "b6", "b7")]
        route = {"id": "rgb", "controller": "SCAN", "kind": "display", "pins": pins}
        with self.assertRaisesRegex(ValueError, "explicit timing"):
            engine.validate_graphics({"mode": "rgb-scanout", "drain_us": 1000, "irq_priority": 5}, route)
        pins[4]["af"] = 14
        with self.assertRaisesRegex(ValueError, "color/control roles"):
            engine.validate_graphics({"mode": "rgb-scanout", "drain_us": 1000, "irq_priority": 5}, route)
