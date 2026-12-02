"""Verify that CTC uses the board's reviewed crystal and a dedicated platform."""

from pathlib import Path
import shutil
import tempfile
import unittest

from tools.configure import configure


BOARD = Path(__file__).resolve().parents[4] / "boards/gd32f470_liangshan"
ASSEMBLY = BOARD / "assemblies/ctc-lxtal.toml"


class CtcAdmission(unittest.TestCase):
    def test_crystal_assembly_reserves_both_oscillator_pins(self):
        ir = configure.resolve_ir(ASSEMBLY)
        self.assertEqual(ir.clock_profile, "irc16")
        self.assertFalse(ir.controllers)
        self.assertEqual({c.key for c in ir.claims if c.owner == "lxtal"},
                         {"pin:PC14", "pin:PC15"})

    def test_copied_board_cannot_admit_its_own_hardware_claim(self):
        with tempfile.TemporaryDirectory() as area:
            directory = Path(area)
            shutil.copy(BOARD / "board.json", directory / "board.json")
            app = directory / "app.toml"
            app.write_text(ASSEMBLY.read_text().replace(
                'board = "gd32f470_liangshan"', 'board_package = "."'))
            with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                configure.resolve_ir(app)

    def test_another_clock_consumer_cannot_join(self):
        with tempfile.TemporaryDirectory() as area:
            app = Path(area) / "app.toml"
            app.write_text(ASSEMBLY.read_text() +
                           '\n[crc.checksum]\nbinding="checksum"\nmode="crc32-words"\n')
            with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                configure.resolve_ir(app)
