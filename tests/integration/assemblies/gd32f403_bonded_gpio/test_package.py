"""Exact F403 GPIO pad policy and same-bank input/output assembly."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent
ROOT = FIXTURE.parents[3]


class BondedPads(unittest.TestCase):
    def test_twenty_five_exact_parts_share_pa0_pa1_without_an_oscillator_remap(self):
        catalog = json.loads((ROOT / "soc/gd32/gd32f403/facts/soc.json").read_text())["variants"]
        board = json.loads((FIXTURE / "board/board.json").read_text())
        self.assertEqual(len(catalog), 25)
        for part, variant in catalog.items():
            with self.subTest(part=part), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                (root / "board").mkdir()
                cfg = root / "assembly.toml"
                cfg.write_text((FIXTURE / "assembly.toml").read_text())
                description = {**board, "soc": part}
                bp = root / "board/board.json"
                bp.write_text(json.dumps(description))
                resolved = configure.resolve_ir(cfg)
                self.assertEqual([(p.controller, p.mode) for p in resolved.controllers],
                                 [("GPIOA", "input"), ("GPIOA", "output")])
                excluded = set("PA13 PA14 PA15 PB2 PB3 PB4 PC13 PC14 PC15".split())
                expected = {"pad-" + pin.lower() for pin in variant["pins"] if pin not in excluded}
                actual = {name for name in resolved.routes if name.startswith("pad-")}
                self.assertEqual(actual, expected)
                counts = {"LQFP48": 26, "LQFP64": 40, "LQFP100": 71, "BGA100": 71, "LQFP144": 103}
                self.assertEqual(len(actual), counts[variant["package"]])
                self.assertTrue(all(set(resolved.routes[name]["modes"]) == {"input", "output"} for name in actual))
                self.assertFalse(resolved.physical_qualified)
                for pin in ("PA13", "PB2", "PC14", "PC13",
                            "PD0" if variant["package"] in ("LQFP48", "LQFP64") else "PH0"):
                    invalid = dict(description)
                    invalid["bindings"] = [{**b, "route": "pad-" + pin.lower(),
                                            "controller": "GPIO" + pin[1]}
                                           if i == 0 else b for i, b in enumerate(board["bindings"])]
                    bp.write_text(json.dumps(invalid))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(cfg)

    def test_two_bindings_cannot_lease_the_same_pad(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "board").mkdir()
            board["bindings"][1]["route"] = "pad-pa0"
            (root / "board/board.json").write_text(json.dumps(board))
            assembly = root / "assembly.toml"
            assembly.write_text((FIXTURE / "assembly.toml").read_text())
            with self.assertRaises(ValueError):
                configure.resolve_ir(assembly)
