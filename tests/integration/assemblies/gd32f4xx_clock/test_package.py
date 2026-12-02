"""Cold clock admission uses the exact part, Board crystal and code Flash."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / "boards/gd32f470_liangshan"
HIGH = BOARD / "assemblies/clock-240.toml"


class LiangshanClockTests(unittest.TestCase):
    def test_clock_tree_and_crystal_pads(self):
        ir = configure.resolve_ir(HIGH)
        self.assertEqual((ir.clock["core_hz"], ir.clock["apb1_hz"], ir.clock["apb2_hz"],
                          ir.clock["apb1_timer_hz"], ir.clock["apb2_timer_hz"],
                          ir.clock["pll48_hz"]), (240000000, 60000000, 120000000, 120000000,
                                                   240000000, 48000000))
        self.assertEqual({"pin:PH0", "pin:PH1"},
                         {c.key for c in ir.claims if c.owner == "system-clock"})
        normal = configure.resolve_ir(BOARD / "assemblies/led-console.toml")
        self.assertEqual(16000000, normal.clock["core_hz"])
        self.assertFalse(any(c.owner == "system-clock" for c in normal.claims))

    def test_refuses_unreviewed_part_board_or_oscillator(self):
        for field, value, message in (("id", "other-board", "execution scope"),
                                      ("soc", "GD32F470ZET6", "execution scope"),
                                      ("clocks", {"hse_hz": 8000000}, "Board oscillator"),
                                      ("clocks", {"hse_hz": 25000000, "hse_bypass": True},
                                       "Board HSE bypass")):
            with self.subTest(field=field), tempfile.TemporaryDirectory() as area:
                root = Path(area)
                custom = json.loads((BOARD / "board.json").read_text())
                custom[field] = value
                if field == "soc":
                    custom["bindings"] = []
                (root / "board.json").write_text(json.dumps(custom))
                assembly = root / "app.toml"
                source = HIGH.read_text()
                if field == "soc":
                    source = source.split("[gpio.status]")[0]
                assembly.write_text(source.replace('board = "gd32f470_liangshan"',
                                                              'board_package = "."'))
                with self.assertRaisesRegex(ValueError, message):
                    configure.resolve_ir(assembly)

    def test_private_copy_cannot_borrow_the_reviewed_board_clock(self):
        for change_pad in (False, True):
            with self.subTest(change_pad=change_pad), tempfile.TemporaryDirectory() as area:
                root = Path(area)
                board = json.loads((BOARD / "board.json").read_text())
                if change_pad:
                    board["bindings"] = [{"id": "status", "controller": "GPIOA",
                                          "route": "gpio-pa4", "mask": 16, "initial": 0}]
                (root / "board.json").write_text(json.dumps(board))
                assembly = root / "app.toml"
                assembly.write_text(HIGH.read_text().replace('board = "gd32f470_liangshan"',
                                                            'board_package = "."'))
                with self.assertRaisesRegex(ValueError, "execution scope"):
                    configure.resolve_ir(assembly)

    def test_high_clock_console_and_code_flash_limits(self):
        console = configure.resolve_ir(BOARD / "assemblies/console-240.toml")
        uart, = (device for device in console.controllers if device.kind == "uart")
        self.assertEqual((uart.controller, uart.mode, console.clock["apb2_hz"]),
                         ("USART0", "irq-byte-event", 120000000))
        other = (BOARD / "assemblies/watchdog.toml").read_text().replace(
            'clock = "irc16"', 'clock = "hxtal25-pll240"')
        source = HIGH.read_text()
        for changed, rejection in (
                (other, "execution scope"),
                (source.replace("65536", "786433"), "Flash"),
                (source.replace("65536", "65536\nimage_prefix_bytes = 737280"), "Image offset")):
            with self.subTest(source=changed), tempfile.TemporaryDirectory() as area:
                assembly = Path(area) / "app.toml"
                assembly.write_text(changed)
                with self.assertRaisesRegex(ValueError, rejection):
                    configure.resolve_ir(assembly)
