"""Verify that CTC uses the board's reviewed crystal and a dedicated platform."""

from pathlib import Path
import shutil
import tempfile
import unittest

from tools.configure import configure


BOARDS = Path(__file__).resolve().parents[4] / "boards"
CASES = (("gd32f470_liangshan", "irc16"), ("gd32f403z_eval", "irc8"))


class CtcAdmission(unittest.TestCase):
    def test_crystal_assembly_reserves_both_oscillator_pins(self):
        for board, clock in CASES:
            with self.subTest(board=board):
                ir = configure.resolve_ir(BOARDS / board / "assemblies/ctc-lxtal.toml")
                self.assertEqual(ir.clock_profile, clock)
                self.assertFalse(ir.controllers)
                self.assertFalse(ir.physical_qualified)
                self.assertEqual({c.key for c in ir.claims if c.owner == "lxtal"},
                                 {"pin:PC14", "pin:PC15"})

    def test_copied_board_cannot_admit_its_own_hardware_claim(self):
        for board, _ in CASES:
            with self.subTest(board=board), tempfile.TemporaryDirectory() as area:
                directory = Path(area)
                shutil.copy(BOARDS / board / "board.json", directory / "board.json")
                app = directory / "app.toml"
                assembly = BOARDS / board / "assemblies/ctc-lxtal.toml"
                app.write_text(assembly.read_text().replace(
                    f'board = "{board}"', 'board_package = "."'))
                with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                    configure.resolve_ir(app)

    def test_another_clock_consumer_cannot_join(self):
        for board, _ in CASES:
            with self.subTest(board=board), tempfile.TemporaryDirectory() as area:
                app = Path(area) / "app.toml"
                assembly = BOARDS / board / "assemblies/ctc-lxtal.toml"
                app.write_text(assembly.read_text() +
                               '\n[crc.checksum]\nbinding="checksum"\nmode="crc32-words"\n')
                with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                    configure.resolve_ir(app)
