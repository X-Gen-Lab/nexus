"""The F403 PLL route is an opt-in exact-board, exact-assembly preset."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


BOARD = Path(__file__).resolve().parents[4] / "boards/gd32f403z_eval"
HIGH = BOARD / "assemblies/clock-168.toml"


class F403ClockProfileTest(unittest.TestCase):
    def test_fixed_domains_and_oscillator_ownership(self):
        high = configure.resolve_ir(HIGH)
        self.assertEqual(tuple(high.clock[name + "_hz"] for name in
                               ("input", "core", "apb1", "apb2", "apb1_timer", "apb2_timer")),
                         (25000000, 168000000, 84000000, 168000000, 168000000, 168000000))
        self.assertFalse(high.physical_qualified)
        self.assertEqual({c.key for c in high.claims if c.owner == "system-clock"},
                         {"pin:PD0", "pin:PD1"})
        self.assertEqual({(item.kind, item.mode) for item in high.controllers},
                         {("gpio", "output"), ("crc", "crc32-words")})
        low = configure.resolve_ir(BOARD / "assemblies/user-led.toml")
        self.assertEqual(low.clock["core_hz"], 8000000)
        self.assertFalse(any(c.owner == "system-clock" for c in low.claims))

    def test_outside_scope_rejects_other_consumers_or_flash_size(self):
        source = HIGH.read_text()
        uart = (BOARD / "assemblies/com0.toml").read_text().replace(
            'clock = "irc8"', 'clock = "hxtal25-pll168"')
        freertos = (BOARD / "assemblies/freertos-led.toml").read_text().replace(
            'clock = "irc8"', 'clock = "hxtal25-pll168"')
        cases = ((uart, "execution scope"),
                 (freertos, "FreeRTOS board, clock and controller routes|execution scope"),
                 (source.replace("65536", "262145"), "Flash"))
        for index, (changed, rejection) in enumerate(cases):
            with self.subTest(case=index), tempfile.TemporaryDirectory() as area:
                assembly = Path(area) / "app.toml"
                assembly.write_text(changed)
                with self.assertRaisesRegex(ValueError, rejection):
                    configure.resolve_ir(assembly)

    def test_private_board_cannot_reuse_clock_by_copying_the_identity(self):
        for clocks, message in (({"hse_hz": 25000000, "hse_bypass": False}, "execution scope"),
                                ({"hse_hz": 8000000}, "Board oscillator"),
                                ({"hse_hz": 25000000, "hse_bypass": True}, "Board HSE bypass")):
            with self.subTest(clocks=clocks), tempfile.TemporaryDirectory() as area:
                target = Path(area)
                board = json.loads((BOARD / "board.json").read_text())
                board["clocks"] = clocks
                (target / "board.json").write_text(json.dumps(board))
                assembly = target / "app.toml"
                assembly.write_text(HIGH.read_text().replace('board = "gd32f403z_eval"',
                                                              'board_package = "."'))
                with self.assertRaisesRegex(ValueError, message):
                    configure.resolve_ir(assembly)
