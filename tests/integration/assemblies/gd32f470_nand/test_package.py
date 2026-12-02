"""Exact physical NAND bank, chip select, geometry and read-only scope."""
from pathlib import Path
from tempfile import TemporaryDirectory
from shutil import copytree
import unittest
from tools.configure import configure

ASSEMBLY = Path(__file__).with_name("assembly.toml")

class NandSelection(unittest.TestCase):
    def test_first_nand_is_bank_one(self):
        result = configure.resolve_ir(ASSEMBLY)
        self.assertFalse(result.physical_qualified)
        self.assertEqual(result.devices[0].options.address, 0x70000000)
        self.assertEqual(result.devices[0].options.mode, "raw-read-page")
        self.assertEqual(result.devices[0].options.geometry.row_cycles, 2)
        self.assertEqual(len(result.controllers[0].pins), 14)

    def test_bound_pad_roles_and_rejected_protocols(self):
        result = configure.resolve_ir(ASSEMBLY)
        signals = {v["function"]: (v["pin"], v["af"]) for v in result.controllers[0].pins}
        expected = dict(zip(("EXMC_D" + str(i) for i in range(8)),
                            "PD14 PD15 PD0 PD1 PE7 PE8 PE9 PE10".split()))
        expected.update(EXMC_INT1="PG6", EXMC_NCE1="PD7", EXMC_A16="PD11",
                        EXMC_A17="PD12", EXMC_NOE="PD4", EXMC_NWE="PD5")
        self.assertEqual(signals, {key: (value, 12) for key, value in expected.items()})
        text = ASSEMBLY.read_text()
        for before, after in (
            ("bank = 1", "bank = 2"), ("bank = 1", "bank = 3"),
            ("width = 8", "width = 16"), ("oob_bytes = 64", "oob_bytes = 128"),
            ("wait_signal = false", "wait_signal = true"), ("wait = 3", "wait = 2"),
            ("row_cycles = 2", "row_cycles = 3"), ("ready_delay_us = 1", "ready_delay_us = 0"),
            ("ecc_bytes = 512", "ecc_bytes = 256"), ("irc16", "hxtal25-pll240"),
        ):
            with self.subTest(change=(before, after)), TemporaryDirectory() as tmp:
                path = Path(tmp) / "assembly.toml"
                copytree(ASSEMBLY.parent / "board", path.parent / "board")
                path.write_text(text.replace(before, after))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(path)
