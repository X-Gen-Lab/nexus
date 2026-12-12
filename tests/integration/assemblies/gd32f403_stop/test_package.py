"""The F403 K2 wake receipt can be built only on the exact cold assembly."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure import matrix


ROOT = Path(__file__).resolve().parents[4]
BOARD = ROOT / "boards/gd32f403z_eval"
STOP = BOARD / "assemblies/key-stop.toml"


class F403StopTest(unittest.TestCase):
    def test_selects_exact_cold_assembly_with_dedicated_pin(self):
        result = configure.resolve_ir(STOP)
        self.assertEqual((result.part, result.backend, result.clock["core_hz"]),
                         ("GD32F403ZET6", "baremetal", 8000000))
        self.assertFalse(result.controllers)
        self.assertFalse(result.physical_qualified)
        self.assertTrue(any(claim.key == "pin:PA0" for claim in result.claims))
        entries = json.loads((ROOT / matrix.CATALOGUE).read_text())["assemblies"]
        self.assertEqual(entries.count(STOP.relative_to(ROOT).as_posix()), 1)

    def test_rejects_other_clock_peripheral_or_second_option(self):
        base = STOP.read_text()
        variants = (
            base.replace('clock = "irc8"', 'clock = "hxtal25-pll168"'),
            base + '\n[gpio.status]\nbinding = "status"\nmode = "output"\n',
            base.replace('stop_wakeup = "key-k2-pa0"',
                         'stop_wakeup = "key-k2-pa0"\nctc_reference = "running-lxtal32768"'),
        )
        for index, source in enumerate(variants):
            with self.subTest(case=index), tempfile.TemporaryDirectory() as area:
                assembly = Path(area) / "app.toml"
                assembly.write_text(source)
                with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                    configure.resolve_ir(assembly)

    def test_rejects_a_copied_board_even_with_the_official_identity(self):
        with tempfile.TemporaryDirectory() as area:
            target = Path(area)
            (target / "board.json").write_bytes((BOARD / "board.json").read_bytes())
            assembly = target / "app.toml"
            assembly.write_text(STOP.read_text().replace('board = "gd32f403z_eval"',
                                                         'board_package = "."'))
            with self.assertRaisesRegex(ValueError, "reviewed hardware assembly"):
                configure.resolve_ir(assembly)
