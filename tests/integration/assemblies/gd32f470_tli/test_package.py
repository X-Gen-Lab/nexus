"""Exact C7380512 FPC2 and U2 GD32 scanout composition."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure

ROOT = Path(__file__).resolve().parents[4]
ASSEMBLY = ROOT / "boards/gd32f470_liangshan/assemblies/rgb-panel.toml"


class TliPanel(unittest.TestCase):
    def test_fitted_panel_and_frame_store(self):
        ir = configure.resolve_ir(ASSEMBLY)
        self.assertEqual({c.kind for c in ir.controllers}, {"gpio", "external_bus", "display"})
        panel = next(c for c in ir.controllers if c.kind == "display")
        light = next(c for c in ir.controllers if c.kind == "gpio")
        self.assertEqual(light.pins[0]["pin"], "PD13")
        self.assertEqual(ir.devices[0].options.mode, "cpu-graphics-exclusive")
        self.assertEqual(ir.devices[0].options.parameters.bytes, 32 << 20)
        self.assertFalse(ir.physical_qualified)
        self.assertEqual(ir.clock["pixel_hz"], 32000000)
        pins = {p["function"]: (p["pin"], p["af"]) for p in panel.pins}
        expected = dict(zip(
            "clk hsync vsync de r3 r4 r5 r6 r7 g2 g3 g4 g5 g6 g7 b3 b4 b5 b6 b7".split(),
            "PG7 PC6 PA4 PF10 PB0 PA11 PA12 PA8 PG6 PA6 PG10 PB10 PB11 PC7 PD3 PG11 PG12 PA3 PB8 PB9".split()))
        self.assertEqual(pins, {role: (pin, 9 if role in {"r3", "g3", "b4"} else 14)
                                for role, pin in expected.items()})
        self.assertFalse({"controller:IPA", "controller:TLI"} &
                         {claim.key for claim in configure.resolve_ir(
                             ASSEMBLY.with_name("sdram.toml")).claims})

    def test_u2_scanout_lease_does_not_grant_the_internal_ipa_access(self):
        ir = configure.resolve_ir(ASSEMBLY)
        policy = ir.provider_context.provider.domain_policies.EXTERNAL_BUS
        owner = {"id": "memory", "kind": "external_bus", "controller": "EXMC_SDRAM",
                 "mode": "sdram-controller"}
        endpoint = {"id": "ram", "controller": "memory", "driver": "memory_window-endpoint",
                    "mode": "cpu-graphics-exclusive"}
        display = {"id": "panel", "kind": "display", "memory_window": "ram"}
        controllers = [display, owner]
        policy.complete_plan(controllers, [endpoint])
        self.assertEqual(controllers, [owner, display])
        image = {"id": "renderer", "kind": "image", "memory_window": "ram"}
        with self.assertRaisesRegex(ValueError, "graphics-owned SDRAM endpoint"):
            policy.complete_plan([owner, display, image], [endpoint])

    def test_missing_fitted_hardware_and_unreviewed_timing(self):
        source = ASSEMBLY.read_text()
        for before, after in (
            ('fpc2 = "c7380512-rgb565"', ''), ('c7380512-rgb565', 'fpc1-8080'),
            ('sdram_u2 = "w9825g6kh-6i-v01"', ''),
            ('hxtal25-pll240-rgb32', 'hxtal25-pll240'),
            ('memory_window = "ram"', ''), ('memory_window = "ram"', 'memory_window = "other"'),
            ('cpu-graphics-exclusive', 'cpu-window'), ('baremetal', 'freertos'),
            ('hback_porch = 150', 'hback_porch = 149'), ('width = 800', 'width = 640'),
            ('de_polarity = "active-low"', 'de_polarity = "active-high"'),
            ('rgb565"', 'argb8888"'), ('drain_us = 50000', 'drain_us = 1'),
            ('layer = 0', 'layer = 1'), ('calls_os = false', 'calls_os = true'),
        ):
            with self.subTest(change=(before, after)), TemporaryDirectory() as tmp:
                candidate = Path(tmp) / "test.toml"
                candidate.write_text(source.replace(before, after))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(candidate)
