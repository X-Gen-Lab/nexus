"""Check byte/halfword address conversion, separate timing and shared pins."""
import json
import unittest
from pathlib import Path
from shutil import copytree
from tempfile import TemporaryDirectory
from tools.configure import configure

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class PanelSelection(unittest.TestCase):
    def test_a16_is_ahb_byte_bit_17_for_x16(self):
        result = configure.resolve_ir(ASSEMBLY)
        self.assertFalse(result.physical_qualified)
        bank, = result.controllers
        panel, = result.devices
        self.assertEqual(len(bank.pins), 20)
        self.assertEqual(panel.options.command_address, 0x68000000)
        self.assertEqual(panel.options.data_address, 0x68020000)
        pins = {p["function"]: (p["pin"], p["af"]) for p in bank.pins}
        self.assertEqual(pins["EXMC_A16"], ("PD11", 12))
        self.assertEqual(pins["EXMC_NE2"], ("PG10", 12))
        self.assertEqual(panel.options.read_timing.data_setup, 8)
        self.assertEqual(panel.options.write_timing.data_setup, 3)

    def test_exact_timing_clock_package_and_exmc_ownership(self):
        for change in ("read", "write", "clock", "part", "controller", "pad"):
            with self.subTest(change=change), TemporaryDirectory() as tmp:
                dest = Path(tmp) / "fixture"
                copytree(ASSEMBLY.parent, dest)
                asm, manifest = dest / "assembly.toml", dest / "board/board.json"
                data = json.loads(manifest.read_text())
                t = asm.read_text()
                if change == "read":
                    t = t.replace("data_setup=8", "data_setup=3")
                elif change == "write":
                    t = t.replace("address_setup=3", "address_setup=2")
                elif change == "clock":
                    t = t.replace("irc16", "hxtal25-pll240")
                elif change == "part":
                    data["soc"] = "GD32F470VGT6"
                else:
                    data["reserved_resources"].append("controller:EXMC" if change == "controller" else "PD11")
                manifest.write_text(json.dumps(data))
                asm.write_text(t)
                with self.assertRaises(ValueError):
                    configure.resolve_ir(asm)
