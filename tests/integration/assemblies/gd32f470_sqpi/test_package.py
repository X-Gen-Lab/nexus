"""Constrain the CPU window to its dedicated serial engine and fitted part."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure


class SqpiTests(unittest.TestCase):
    fixture = Path(__file__).resolve().parent
    root = fixture.parents[3]

    def test_selected_geometry_clock_pads_and_shared_exmc_claim(self):
        ir = configure.resolve_ir(self.fixture / "assembly.toml")
        owner, = ir.controllers
        endpoint, = ir.devices
        self.assertEqual((owner.controller, owner.mode), ("EXMC_SQPI", "sqpi-psram"))
        self.assertEqual((endpoint.options.address, endpoint.options.bytes,
                          endpoint.options.clock_divisor), (0x60000000, 8 << 20, 8))
        claims = {c.key for c in ir.claims}
        self.assertIn("controller:EXMC", claims)
        for pad in ("PD3", "PD7", "PD14", "PD15", "PD0", "PD1"):
            self.assertIn("pin:" + pad, claims)
        with TemporaryDirectory() as tmp:
            configure.generate(ir, Path(tmp))
            c = (Path(tmp) / "bindings.c").read_text()
            self.assertIn("nx_gd_sqpi_prepare", c)
            self.assertNotIn("nx_gd_sdram_prepare", c)

    def test_wrong_device_clock_wiring_and_timing_are_rejected(self):
        base = (self.fixture / "assembly.toml").read_text().replace(
            'board_package="board"', 'board_package="' + str(self.fixture / "board") + '"')
        with TemporaryDirectory() as tmp:
            src = Path(tmp) / "bad.toml"
            for old, new in (
                    ("APS6404L-3SQR-SN", "APS6404L-3SQRX-SN"),
                    ("aps6404l-3sqr-sn-cold-spi", "unknown"),
                    ("hxtal25-pll240", "irc16"), ("33000000", "60000000"),
                    ("max_cs_low_us=8", "max_cs_low_us=3"),
                    ("cs_high_ns=18", "cs_high_ns=1"), ("powerup_us=150", "powerup_us=1"),
                    ('binding="psram"', 'binding="exmc"'), ("cpu-window", "startup-memory")):
                with self.subTest(value=new):
                    src.write_text(base.replace(old, new))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(src)

    def test_named_board_and_unqualified_packages_do_not_gain_the_window(self):
        routes = json.loads((self.root / "soc/gd32/gd32f4xx/facts/routes.json").read_text())["routes"]
        for item in routes:
            if item["id"] in {"exmc-sqpi-bank0", "exmc-ne0-aps6404l"}:
                self.assertEqual(item["variants"], ["GD32F470ZGT6"])
        for board in ("gd32f403z_eval", "gd32f470_liangshan"):
            data = json.loads((self.root / "boards" / board / "board.json").read_text())
            self.assertFalse(any(b["controller"] == "EXMC_SQPI" for b in data["bindings"]))
