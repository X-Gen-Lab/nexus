"""Resolve independent capture and encoder sources and their physical conflicts."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


class TimerInputs(unittest.TestCase):
    def test_exact_parts_share_the_reviewed_gpio_and_timers(self):
        parts = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]
        with tempfile.TemporaryDirectory() as name:
            area = Path(name)
            board = json.loads((HERE / "board/board.json").read_text())
            assembly = area / "assembly.toml"
            assembly.write_text((HERE / "assembly.toml").read_text().replace('board_package = "board"', 'board_package = "."'))
            for part, facts in parts.items():
                with self.subTest(part=part):
                    self.assertTrue({"PA0", "PA1", "PB6"}.issubset(facts["pins"]))
                    board["soc"] = part
                    (area / "board.json").write_text(json.dumps(board))
                    ir = configure.resolve_ir(assembly)
                    source = bindings.emit(ir)[1]
                    self.assertIn("nx_gd_encoder_prepare", source)
                    self.assertEqual(source.count("void TIMER3_IRQHandler(void) {"), 1)
                    self.assertNotIn("void TIMER4_IRQHandler(void) {", source)
                    self.assertFalse(any(claim.key.startswith(("dma:", "irq:")) and
                                         claim.owner == "position" for claim in ir.claims))

    def test_watchdog_frequency_probe_and_position_cannot_own_timer4_together(self):
        with tempfile.TemporaryDirectory() as name:
            area = Path(name)
            board = json.loads((HERE / "board/board.json").read_text())
            board["bindings"].append({"id": "supervisor", "controller": "FWDGT", "route": "fwdgt-irc32k"})
            (area / "board.json").write_text(json.dumps(board))
            selected = (HERE / "assembly.toml").read_text().replace('board_package = "board"', 'board_package = "."')
            assembly = area / "assembly.toml"
            assembly.write_text(selected + '\n[watchdog.supervisor]\nbinding="supervisor"\nmode="independent"\n')
            with self.assertRaisesRegex(ValueError, "TIMER4"):
                configure.resolve_ir(assembly)
