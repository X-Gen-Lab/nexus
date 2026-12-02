"""KEY_UP power has an exact Board, pin, clock and empty controller graph."""
from pathlib import Path
import shutil
import tempfile
import unittest
from tools.configure import configure


BOARD = Path(__file__).resolve().parents[4] / "boards/gd32f470_liangshan"
ASSEMBLY = BOARD / "assemblies/key-stop.toml"


class KeyStopAdmission(unittest.TestCase):
    def test_named_board_and_exclusive_key(self):
        result = configure.resolve_ir(ASSEMBLY)
        self.assertEqual(result.clock_profile, "irc16")
        self.assertFalse(result.controllers)
        self.assertTrue(any(c.key == "pin:PA0" and c.owner == "key-up" for c in result.claims))

    def test_byte_identical_copied_board_is_rejected(self):
        with tempfile.TemporaryDirectory() as area:
            p = Path(area)
            shutil.copy(BOARD / "board.json", p / "board.json")
            app = p / "app.toml"
            app.write_text(ASSEMBLY.read_text().replace('board = "gd32f470_liangshan"',
                                                        'board_package = "."'))
            with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                configure.resolve_ir(app)

    def test_other_controllers_cannot_share_the_platform(self):
        with tempfile.TemporaryDirectory() as area:
            app = Path(area) / "app.toml"
            app.write_text(ASSEMBLY.read_text() +
                           '\n[crc.checksum]\nbinding="checksum"\nmode="crc32-words"\n')
            with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                configure.resolve_ir(app)
