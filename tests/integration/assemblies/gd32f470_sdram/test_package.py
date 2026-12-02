"""Liangshan U2 geometry and the board-authorized SDRAM signal set."""
from pathlib import Path
import unittest

from tools.configure import configure

ROOT = Path(__file__).resolve().parents[4]
ASSEMBLY = ROOT / "boards/gd32f470_liangshan/assemblies/sdram.toml"


class LiangshanSdram(unittest.TestCase):
    def test_board_geometry_and_pin_ownership(self):
        result = configure.resolve_ir(ASSEMBLY)
        self.assertFalse(result.physical_qualified)
        self.assertEqual(result.devices[0].options.address, 0xc0000000)
        self.assertEqual(result.devices[0].options.parameters.bytes, 32 << 20)
        self.assertEqual(len(result.controllers[0].pins), 39)

    def test_exact_signals_and_internal_budget(self):
        result = configure.resolve_ir(ASSEMBLY)
        pins = {p["function"]: p["pin"] for p in result.controllers[0].pins}
        expected = dict(zip(("EXMC_A" + str(i) for i in (*range(13), 14, 15)),
                            ("PF0", "PF1", "PF2", "PF3", "PF4", "PF5", "PF12",
                             "PF13", "PF14", "PF15", "PG0", "PG1", "PG2", "PG4", "PG5")))
        data = ("PD14", "PD15", "PD0", "PD1", *(f"PE{i}" for i in range(7, 16)),
                "PD8", "PD9", "PD10")
        expected.update({f"EXMC_D{i}": pin for i, pin in enumerate(data)})
        expected.update({"EXMC_SDNWE": "PC0", "EXMC_SDNE0": "PC2", "EXMC_SDCKE0": "PC3",
                         "EXMC_SDNRAS": "PF11", "EXMC_SDCLK": "PG8", "EXMC_SDNCAS": "PG15",
                         "EXMC_NBL0": "PE0", "EXMC_NBL1": "PE1"})
        self.assertEqual(pins, expected)
        self.assertTrue(all(p["af"] == 12 for p in result.controllers[0].pins))
        self.assertIn("controller:EXMC", {claim.key for claim in result.claims})
        baseline = configure.resolve_ir(ASSEMBLY.with_name("clock-240.toml"))
        self.assertEqual(baseline.physical_part.memory, result.physical_part.memory)
        self.assertEqual(baseline.memory_budget, result.memory_budget)
        self.assertFalse(baseline.devices)
        self.assertNotIn("controller:EXMC", {claim.key for claim in baseline.claims})

    def test_rejects_unfitted_and_unreviewed_combinations(self):
        from tempfile import TemporaryDirectory
        source = ASSEMBLY.read_text()
        for original, changed in (
                ('sdram_u2 = "w9825g6kh-6i-v01"', ""),
                ('sdram_u2 = "w9825g6kh-6i-v01"', 'sdram_u2 = "unknown"'),
                ("row_bits = 13", "row_bits = 12"),
                ("column_bits = 9", "column_bits = 8"),
                ("initial_refreshes = 8", "initial_refreshes = 2"),
                ("powerup_us = 200", "powerup_us = 100"),
                ("nanoseconds = 72", "nanoseconds = 65"),
                ("64000", "128000"), ("sdclk_div = 3", "sdclk_div = 2"),
                ("hxtal25-pll240", "irc16"), ("cpu-window", "graphics-owned"),
                ("baremetal", "freertos")):
            with self.subTest(changed=changed), TemporaryDirectory() as tmp:
                path = Path(tmp) / "assembly.toml"
                path.write_text(source.replace(original, changed))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(path)
