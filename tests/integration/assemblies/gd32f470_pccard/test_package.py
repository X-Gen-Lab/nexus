"""Exact bank3 CompactFlash route and the block provider's admission boundaries."""
import json
import unittest
from pathlib import Path
from shutil import copytree
from tempfile import TemporaryDirectory

from tools.configure import configure

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class CompactFlashSelection(unittest.TestCase):
    def test_reviewed_socket(self):
        result = configure.resolve_ir(ASSEMBLY)
        owner, = result.controllers
        self.assertEqual((owner.controller, owner.options.protocol, owner.options.bus_width),
                         ("EXMC_PCCARD", "compactflash", 16))
        self.assertFalse(result.physical_qualified)
        expected = {
            **dict(zip(("A" + str(i) for i in range(11)),
                       "PF0 PF1 PF2 PF3 PF4 PF5 PF12 PF13 PF14 PF15 PG0".split())),
            **dict(zip(("D" + str(i) for i in range(16)),
                       "PD14 PD15 PD0 PD1 PE7 PE8 PE9 PE10 PE11 PE12 PE13 PE14 PE15 PD8 PD9 PD10".split())),
            "NCE3_0": "PG10", "NCE3_1": "PG11", "NOE": "PD4", "NWE": "PD5",
            "NWAIT": "PD6", "NIORD": "PF6", "NREG": "PF7", "NIOWR": "PF8",
            "CD": "PF9", "INTR": "PF10",
        }
        self.assertEqual({pin["function"]: (pin["pin"], pin["af"]) for pin in owner.pins},
                         {"EXMC_" + name: (pin, 12) for name, pin in expected.items()})

    def test_reject_foreign_card_and_unreviewed_bus(self):
        initial = ASSEMBLY.read_text()
        for field, wrong in (("compactflash", "sd-memory"), ("compactflash", "mmc"),
                             ("width=16", "width=8"), ("max_blocks=1", "max_blocks=2"),
                             ("default", "high-speed"), ("irc16", "hxtal25-pll240"),
                             ('protocol="compactflash"', ''), ("cf-pio-read", "sdio-poll"),
                             ("stop_timeout_us=1000000", "stop_timeout_us=0")):
            with self.subTest(field=field, wrong=wrong), TemporaryDirectory() as tmp:
                path = Path(tmp) / "assembly.toml"
                copytree(ASSEMBLY.parent / "board", path.parent / "board")
                path.write_text(initial.replace(field, wrong))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(path)

    def test_reserved_controller_and_unbonded_package(self):
        for change in ("controller", "package", "detect"):
            with self.subTest(change=change), TemporaryDirectory() as tmp:
                directory = Path(tmp) / "fixture"
                copytree(ASSEMBLY.parent, directory)
                manifest = directory / "board/board.json"
                board = json.loads(manifest.read_text())
                if change == "package":
                    board["soc"] = "GD32F470VGT6"
                else:
                    board["reserved_resources"].append(
                        "controller:EXMC" if change == "controller" else "PF9")
                manifest.write_text(json.dumps(board))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(directory / "assembly.toml")
