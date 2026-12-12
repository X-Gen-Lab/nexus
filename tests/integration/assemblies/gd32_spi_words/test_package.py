"""Exact GD32 SPI0/1 selection and noise-free legacy public endpoints."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure, selected_contracts
from tools.configure.generation import bindings

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


class OrdinarySpi(unittest.TestCase):
    def select(self, family, part=None, *, reserve=None, slower=False, legacy=False):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            board = json.loads((HERE / family / "board.json").read_text())
            if part:
                board["soc"] = part
            if reserve:
                board["reserved_resources"].append(reserve)
            package = path / family
            package.mkdir()
            (package / "board.json").write_text(json.dumps(board))
            content = (HERE / (family + ".toml")).read_text()
            if slower:
                content = content.replace("max_hz = 1000000", "max_hz = 2")
            if legacy:
                content = content.replace('driver = "spi-transaction"', 'driver = "spi-endpoint"', 1)
            assembly = path / "assembly.toml"
            assembly.write_text(content)
            return configure.resolve_ir(assembly)

    def families(self):
        for short, package, selector, count in (
            ("f403", "gd32f403", "gd32f403", 25),
            ("f470", "gd32f4xx", "gd32f470", 18),
        ):
            facts = ROOT / "soc" / "gd32" / package / "facts/soc.json"
            if facts.is_file() and (HERE / short / "board.json").is_file():
                variants = json.loads(facts.read_text())["variants"]
                yield short, [name for name, row in variants.items() if row["device"] == selector], count

    def test_exact_parts_have_two_buses_and_distinct_software_selects(self):
        for family, parts, count in self.families():
            self.assertEqual(len(parts), count)
            for part in parts:
                with self.subTest(part=part):
                    ir = self.select(family, part)
                    self.assertEqual([item.controller for item in ir.controllers], ["SPI0", "SPI1"])
                    self.assertEqual([item.integration.clock_hz for item in ir.controllers],
                                     [8000000 if family == "f403" else 16000000] * 2)
                    self.assertFalse(ir.physical_qualified)
                    for item, device in zip(ir.controllers, ir.devices, strict=True):
                        spec = selected_contracts.describe(item, device)
                        self.assertEqual((spec.word_bits, spec.max_total_units), ((8, 16), 256))
                    self.assertIn("nx_gd32_spi_transaction_ops", bindings.emit(ir)[1])

    def test_rates_reserved_chip_selects_and_data_pads(self):
        for family, parts, _ in self.families():
            for pad in ("PA4", "PA5", "PA6", "PA7", "PB12", "PB13", "PB14", "PB15"):
                with self.subTest(family=family, pad=pad), self.assertRaises(ValueError):
                    self.select(family, parts[0], reserve=pad)
            with self.subTest(family=family), self.assertRaises(ValueError):
                self.select(family, parts[0], slower=True)

    def test_mixed_byte_and_word_endpoints_keep_their_distinct_types(self):
        for family, _, _ in self.families():
            ir = self.select(family, legacy=True)
            self.assertEqual([d.driver for d in ir.devices], ["spi-endpoint", "spi-transaction"])
            body = bindings.emit(ir)[1]
            self.assertIn("nx_gd32_spi_endpoint_ops", body)
            self.assertIn("nx_gd32_spi_transaction_ops", body)
