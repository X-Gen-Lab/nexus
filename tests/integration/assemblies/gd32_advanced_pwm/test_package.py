"""Select the reviewed TIMER0 complementary outputs and independent break input."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


class PairAssembly(unittest.TestCase):
    def test_all_orderable_parts_bind_the_same_package_bonded_af1(self):
        soc = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())
        board = json.loads((HERE / "board/board.json").read_text())
        with tempfile.TemporaryDirectory() as temp:
            area = Path(temp)
            assembly = area / "assembly.toml"
            assembly.write_text((HERE / "assembly.toml").read_text().replace(
                'board_package = "board"', 'board_package = "."'))
            for part, variant in soc["variants"].items():
                with self.subTest(part=part):
                    self.assertTrue({"PA6", "PA7", "PA8"}.issubset(variant["pins"]))
                    board["soc"] = part
                    (area / "board.json").write_text(json.dumps(board))
                    ir = configure.resolve_ir(assembly)
                    source = bindings.emit(ir)[1]
                    self.assertIn("nx_gd_pair_prepare", source)
                    self.assertEqual(source.count("void TIMER0_BRK_TIMER8_IRQHandler(void) {"), 1)

    def test_deadtime_rounding_and_competing_pa6_are_rejected(self):
        board = json.loads((HERE / "board/board.json").read_text())
        template = (HERE / "assembly.toml").read_text().replace('board_package = "board"', 'board_package = "."')
        with tempfile.TemporaryDirectory() as temp:
            area = Path(temp)
            assembly = area / "assembly.toml"
            (area / "board.json").write_text(json.dumps(board))
            assembly.write_text(template.replace("deadtime_ticks = 8", "deadtime_ticks = 129"))
            with self.assertRaisesRegex(ValueError, "deadtime"):
                configure.resolve_ir(assembly)
            board["bindings"].append({"id": "other", "controller": "TIMER2", "route": "timer2-pa6-ch0"})
            (area / "board.json").write_text(json.dumps(board))
            assembly.write_text(template + '\n[pwm.other]\nbinding="other"\nmode="fixed-pwm"\n'
                                'tick_hz=1000000\nperiod_ticks=256\nduty_ticks=64\n')
            with self.assertRaisesRegex(ValueError, "PA6"):
                configure.resolve_ir(assembly)
