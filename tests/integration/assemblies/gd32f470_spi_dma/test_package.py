"""Exact GD32F470 SPI0 DMA route and selected static finite port."""
from pathlib import Path
import shutil
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class F470SpiDmaTests(unittest.TestCase):
    def test_selected_route_owns_both_reviewed_lanes(self):
        ir = configure.resolve_ir(ASSEMBLY)
        spi, = ir.controllers
        self.assertEqual((spi.controller, spi.kind, spi.mode), ("SPI0", "spi", "dma"))
        self.assertEqual(set(spi.dma), {"DMA1:stream0:channel3", "DMA1:stream5:channel3"})
        rendered = bindings.emit(ir)[1]
        for selected in ("nx_gd32_spi_dma_ops", "DMA1_Channel0_IRQHandler",
                         "DMA1_Channel5_IRQHandler", ".size = 196608u"):
            self.assertIn(selected, rendered)
        self.assertNotIn(".begin = 537067520u", rendered)
        self.assertIn(("pin:PA4", "peer"), [(claim.key, claim.owner) for claim in ir.claims])

    def test_unreviewed_part_clock_and_os_fail_closed(self):
        cases = (
            ("board/board.json", "GD32F470ZGT6", "GD32F470ZET6",
             "no reviewed exact-part route"),
            ("assembly.toml", 'backend = "baremetal"', 'backend = "freertos"',
             "Outside the reviewed FreeRTOS"),
            ("assembly.toml", "max_hz = 1000000", "max_hz = 2000000",
             "requires max_hz"),
        )
        for file, old, new, diagnostic in cases:
            with self.subTest(value=new), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                shutil.copytree(ASSEMBLY.parent / "board", root / "board")
                shutil.copyfile(ASSEMBLY, root / ASSEMBLY.name)
                target = root / file
                target.write_text(target.read_text(encoding="utf-8").replace(old, new), encoding="utf-8")
                with self.assertRaisesRegex(configure.ConfigurationError, diagnostic):
                    configure.resolve_ir(root / ASSEMBLY.name)


if __name__ == "__main__":
    unittest.main()
