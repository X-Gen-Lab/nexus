"""Normal generated SPI5 multiline assembly and exact pad resource conflicts."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, selected_contracts
from tools.configure.generation import factory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
VARIANTS = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/soc.json").read_text())["variants"]


class Spi5Quad(unittest.TestCase):
    def resolve(self, part, *, extra="", reserve=None, speed=1000000, flash_cs=False):
        with tempfile.TemporaryDirectory() as directory:
            area = Path(directory)
            (area / "board").mkdir()
            board = json.loads((HERE / "board/board.json").read_text())
            board["soc"] = part
            if flash_cs:
                board["bindings"].append({"id": "flash-cs", "controller": "GPIOG",
                                          "route": "pad-pg8", "mask": 256, "initial": 256})
            if reserve:
                board["reserved_resources"].append(reserve)
            (area / "board/board.json").write_text(json.dumps(board))
            path = area / "assembly.toml"
            path.write_text((HERE / "assembly.toml").read_text().replace("1000000", str(speed)) + extra)
            return configure.resolve_ir(path)

    def test_bonded_pg_route_on_exact_f450_and_f470_i_and_z_parts(self):
        expected = {"PG8", "PG10", "PG11", "PG12", "PG13", "PG14"}
        eligible = [p for p, v in VARIANTS.items()
                    if v["device"] in {"gd32f450", "gd32f470"} and expected <= set(v["pins"])]
        self.assertEqual(len(eligible), 15)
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
        for name in ("GD32F470VGT6", "GD32F470VGH6", "GD32F450VGT6", "GD32F407ZGT6"):
            with self.subTest(part=name), self.assertRaises(ValueError):
                self.resolve(name)
        for pin in ("PG8", "PG13", "PG10", "PG12"):
            with self.subTest(reserved=pin), self.assertRaises(ValueError):
                self.resolve("GD32F470ZGT6", reserve=pin)
        with self.assertRaises(ValueError):
            self.resolve("GD32F470ZGT6", speed=8000000)
        with self.assertRaises(ValueError):
            self.resolve("GD32F470ZGT6", extra='\n[spi.second]\nbinding="quad"\nmode="multiline-poll"\nmax_hz=1000000\n')

    def test_nonselected_family_spi0_keeps_its_byte_endpoint(self):
        cfg = configure.resolve_ir(HERE.with_name("gd32f4xx_startup") / "spi-only.toml")
        self.assertEqual([factory.controller_class(i) for i in cfg.controllers], ["spi"])
        self.assertEqual([d.driver for d in cfg.devices], ["spi-endpoint"])


    def test_another_owner_of_flash_cs_is_rejected(self):
        extra = '\n[gpio.flash_select]\nbinding="flash-cs"\nmode="output"\n'
        with self.assertRaisesRegex(ValueError, "PG8|pin:|conflict"):
            self.resolve("GD32F470ZGT6", extra=extra, flash_cs=True)


    def test_every_other_exact_sku_rejects_the_spi5_default_route(self):
        # Feature Tables 2-1/2-2 list SPI0..2 on 405/407/425/427 and
        # SPI0..4 on V-package 450/470. The latter also lack every PG pad.
        absent = {"gd32f405": 9, "gd32f407": 15, "gd32f425": 10, "gd32f427": 15}
        missing = {"gd32f450": 5, "gd32f470": 10}
        seen = dict.fromkeys((*absent, *missing), 0)
        route = {"PG8", "PG10", "PG11", "PG12", "PG13", "PG14"}
        for part, variant in VARIANTS.items():
            device = variant["device"]
            if device in missing and route <= set(variant["pins"]):
                continue
            with self.subTest(part=part):
                if device in missing:
                    self.assertTrue(route.isdisjoint(variant["pins"]))
                with self.assertRaisesRegex(ValueError, "exact-part route"):
                    self.resolve(part)
            seen[device] += 1
        self.assertEqual(seen, {**absent, **missing})
