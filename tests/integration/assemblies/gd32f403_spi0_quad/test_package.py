"""Normal generated SPI0 multiline assembly and exact pad resource conflicts."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, selected_contracts
from tools.configure.generation import factory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
VARIANTS = json.loads((ROOT / "soc/gd32/gd32f403/facts/soc.json").read_text())["variants"]


class Spi0Quad(unittest.TestCase):
    def resolve(self, part, *, extra="", reserve=None, speed=1000000, flash_cs=False):
        with tempfile.TemporaryDirectory() as directory:
            area = Path(directory)
            (area / "board").mkdir()
            board = json.loads((HERE / "board/board.json").read_text())
            board["soc"] = part
            if flash_cs:
                board["bindings"].append({"id": "flash-cs", "controller": "GPIOA",
                                          "route": "pad-pa4", "mask": 16, "initial": 16})
            if reserve:
                board["reserved_resources"].append(reserve)
            (area / "board/board.json").write_text(json.dumps(board))
            path = area / "assembly.toml"
            path.write_text((HERE / "assembly.toml").read_text().replace("1000000", str(speed)) + extra)
            return configure.resolve_ir(path)

    def test_six_default_pads_on_all_exact_f403_parts(self):
        expected = {"PA2", "PA3", "PA4", "PA5", "PA6", "PA7"}
        eligible = [p for p, v in VARIANTS.items() if expected <= set(v["pins"])]
        self.assertEqual(len(eligible), 25)
        for name in eligible:
            with self.subTest(part=name):
                config = self.resolve(name)
                item, = config.controllers
                self.assertEqual({p["pin"] for p in item.pins}, expected)
                self.assertEqual(factory.controller_class(item), "spi_multiline")
                self.assertEqual(item.mode, "multiline-poll")
                self.assertEqual(item.options.max_hz, 1000000)
                contract = selected_contracts.describe(item)
                self.assertEqual((contract.max_total_units, contract.word_bits), (256, (8,)))
                self.assertFalse(config.physical_qualified)

    def test_other_bonds_clocks_and_multiple_owners_are_rejected(self):
        for pin in ("PA2", "PA3", "PA4", "PA5", "PA6", "PA7"):
            with self.subTest(reserved=pin), self.assertRaises(ValueError):
                self.resolve("GD32F403ZET6", reserve=pin)
        with self.assertRaises(ValueError):
            self.resolve("GD32F403ZET6", speed=8000000)
        with self.assertRaises(ValueError):
            self.resolve("GD32F403ZET6", extra='\n[spi.second]\nbinding="quad"\nmode="multiline-poll"\nmax_hz=1000000\n')


    def test_another_owner_of_flash_cs_is_rejected(self):
        extra = '\n[gpio.flash_select]\nbinding="flash-cs"\nmode="output"\n'
        with self.assertRaisesRegex(ValueError, "PA4|pin:|conflict"):
            self.resolve("GD32F403ZET6", extra=extra, flash_cs=True)
