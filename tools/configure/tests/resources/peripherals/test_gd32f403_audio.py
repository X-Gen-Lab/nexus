"""Exact GD32F403ZET6 I2S1 transmit route and service bounds."""
import json
from pathlib import Path
from shutil import copytree
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure, selected_contracts


class Gd403AudioTests(unittest.TestCase):
    fixture = configure.ROOT / "tests/integration/assemblies/gd32f403_i2s"

    def test_contract_and_shared_resources(self):
        result = configure.resolve_ir(self.fixture / "assembly.toml")
        audio, = result.controllers
        self.assertEqual((audio.controller, audio.mode, audio.dma),
                         ("I2S1", "master-tx-blocks", ("DMA0:channel4",)))
        self.assertEqual((audio.options.rate_numerator, audio.options.rate_denominator,
                          audio.options.divider, audio.options.odd), (15625, 1, 8, False))
        claims = {claim.key for claim in result.claims if claim.owner == "sound"}
        self.assertTrue({"pin:PB12", "pin:PB13", "pin:PB15", "controller:SPI1",
                         "dma:DMA0:channel4"}.issubset(claims))
        cap, = selected_contracts.for_configuration(result)
        self.assertTrue({"TX_DMA", "BLOCK_STREAM"}.issubset(cap.features))
        self.assertEqual((cap.unit_bytes, cap.max_transfer_units), (4, 16))
        self.assertFalse(cap.physical_qualified)

    def test_unsupported_formats_clock_bounds_and_service(self):
        with TemporaryDirectory() as directory:
            project = copytree(self.fixture, Path(directory) / "project")
            path = project / "assembly.toml"
            source = path.read_text()
            for old, new in (("master-tx-blocks", "master-rx-blocks"),
                             ("mclk = false", "mclk = true"),
                             ("25000", "23437"), ("17000", "15953"), ("300", "500"),
                             ("sample_bits = 16", "sample_bits = 24")):
                with self.subTest(new=new):
                    path.write_text(source.replace(old, new))
                    with self.assertRaises(configure.ConfigurationError):
                        configure.resolve_ir(path)

    def test_foreign_claims_block_selection(self):
        with TemporaryDirectory() as directory:
            project = copytree(self.fixture, Path(directory) / "project")
            path = project / "board/board.json"
            source = json.loads(path.read_text())
            for resource in ("dma:DMA0:channel4", "controller:SPI1", "pin:PB15"):
                with self.subTest(resource=resource):
                    board = dict(source, reserved_resources=[resource])
                    path.write_text(json.dumps(board))
                    with self.assertRaisesRegex(ValueError, "Resource conflict"):
                        configure.resolve_ir(project / "assembly.toml")
