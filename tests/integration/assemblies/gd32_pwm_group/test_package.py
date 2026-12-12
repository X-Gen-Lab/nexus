"""Prove the full three-phase pad tuple and exclusive TIMER0 personality."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
PINS = {"PE8", "PE9", "PE10", "PE11", "PE12", "PE13", "PE15"}


class GroupAssembly(unittest.TestCase):
    def test_exact_order_codes_require_all_six_outputs_and_the_break_pad(self):
        variants = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]
        counts = [0, 0]
        with tempfile.TemporaryDirectory() as d:
            parent = Path(d)
            board = json.loads((HERE / "board/board.json").read_text())
            assembly = parent / "assembly.toml"
            assembly.write_text((HERE / "assembly.toml").read_text().replace('board_package = "board"', 'board_package = "."'))
            for part, row in variants.items():
                with self.subTest(part=part):
                    board["soc"] = part
                    (parent / "board.json").write_text(json.dumps(board))
                    if not PINS.issubset(row["pins"]):
                        with self.assertRaisesRegex(ValueError, "no reviewed exact-part route"):
                            configure.resolve_ir(assembly)
                        counts[0] += 1
                        continue
                    ir = configure.resolve_ir(assembly)
                    self.assertEqual(ir.controllers[0].options.master_trigger, "oc4ref")
                    source = bindings.emit(ir)[1]
                    self.assertEqual(source.count("void TIMER0_BRK_TIMER8_IRQHandler(void) {"), 1)
                    self.assertIn("nx_gd_group_irq", source)
                    counts[1] += 1
        self.assertEqual(counts, [13, 66])

    def test_same_controller_and_unreviewed_trigger_modes_are_refused(self):
        board = json.loads((HERE / "board/board.json").read_text())
        template = (HERE / "assembly.toml").read_text().replace('board_package = "board"', 'board_package = "."')
        with tempfile.TemporaryDirectory() as d:
            area = Path(d)
            (area / "board.json").write_text(json.dumps(board))
            asm = area / "assembly.toml"
            asm.write_text(template.replace('"oc4ref"', '"update"'))
            with self.assertRaisesRegex(ValueError, "master trigger"):
                configure.resolve_ir(asm)
            board["bindings"].append({"id": "pair", "controller": "TIMER0", "route": "timer0-pa8-pa7-pa6"})
            (area / "board.json").write_text(json.dumps(board))
            individual = (HERE.parent / "gd32_advanced_pwm/assembly.toml").read_text().split("[advanced_pwm.pair]", 1)[1]
            asm.write_text(template + '\n[advanced_pwm.pair]' + individual.replace('binding = "pwm0"', 'binding = "pair"'))
            with self.assertRaisesRegex(ValueError, "TIMER0"):
                configure.resolve_ir(asm)
