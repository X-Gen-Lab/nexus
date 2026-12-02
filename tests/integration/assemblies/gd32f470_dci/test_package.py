"""Exact F470 DCI package, geometry, request and SRAM ownership."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from tools.configure import configure


class DciTests(unittest.TestCase):
    fixture = Path(__file__).resolve().parent

    def test_snapshot_has_both_interrupts_and_a_unique_dma_channel(self):
        ir = configure.resolve_ir(self.fixture / "assembly.toml")
        capture, = ir.controllers
        self.assertEqual((capture.kind, capture.controller, capture.mode),
                         ("capture", "DCI", "snapshot-raw"))
        claims = {x.key for x in ir.claims}
        for name in ("PA6", "PA4", "PB7", "PC6", "PC7", "PC8", "PC9",
                     "PC11", "PB6", "PB8", "PB9"):
            self.assertIn("pin:" + name, claims)
        with TemporaryDirectory() as tmp:
            configure.generate(ir, Path(tmp))
            bindings = (Path(tmp) / "bindings.c").read_text()
            self.assertIn("DCI_IRQHandler", bindings)
            self.assertIn("DMA1_Channel1_IRQHandler", bindings)
            self.assertNotIn("DMA1_Channel7_IRQHandler", bindings)

    def test_unqualified_clock_wire_and_mode_options_fail(self):
        src = (self.fixture / "assembly.toml").read_text().replace(
            'board_package="board"', 'board_package="' + str(self.fixture / "board") + '"')
        with TemporaryDirectory() as tmp:
            assembly = Path(tmp) / "assembly.toml"
            for old, new in (
                    ("external-raw-8bit", "unknown"), ("irc16", "hxtal25-pll240"),
                    ("snapshot-raw", "snapshot-jpeg"), ("snapshot-raw", "jpeg-blocks"), ("snapshot-raw", "raw-blocks"),
                    ("1000000", "1000001"), ("frame_divisor=1", "frame_divisor=2"),
                    ("calls_os=false", "calls_os=true"),
                    ("poll_limit=64", "poll_limit=64\ncodes=[1,2,3,4]"),
                    ("poll_limit=64", "poll_limit=64\ncrop={x_clocks=1,y_lines=1,width_clocks=4,height_lines=8}")):
                with self.subTest(new=new):
                    assembly.write_text(src.replace(old, new))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)

    def test_jpeg_uses_a_separately_declared_compressed_source(self):
        ir = configure.resolve_ir(self.fixture / "jpeg.toml")
        controller, = ir.controllers
        self.assertEqual(controller.mode, "snapshot-jpeg")
        with TemporaryDirectory() as tmp:
            configure.generate(ir, Path(tmp))
            self.assertIn(".jpeg = true", (Path(tmp) / "bindings.c").read_text())

    def test_finite_frames_select_a_distinct_factory_and_two_interrupts(self):
        for fmt in ("raw", "jpeg"):
            ir = configure.resolve_ir(self.fixture / ("frames-" + fmt + ".toml"))
            with TemporaryDirectory() as tmp:
                configure.generate(ir, Path(tmp))
                emitted = (Path(tmp) / "bindings.c").read_text()
                self.assertIn("nx_gd_dci_frames_ops", emitted)
                self.assertIn("nx_gd_dci_frames_close", emitted)
                self.assertIn("DMA1_Channel1_IRQHandler", emitted)

    def test_block_streams_require_an_explicit_service_gap(self):
        for fmt in ("raw", "jpeg"):
            p = self.fixture / (fmt + "-blocks.toml")
            ir = configure.resolve_ir(p)
            with TemporaryDirectory() as tmp:
                configure.generate(ir, Path(tmp))
                self.assertIn("nx_gd_dci_blocks_ops", (Path(tmp) / "bindings.c").read_text())
                text = p.read_text().replace('board_package="board"', 'board_package="' + str(self.fixture / "board") + '"').replace('board_package="jpeg-board"', 'board_package="' + str(self.fixture / "jpeg-board") + '"')
                bad = Path(tmp) / "bad.toml"
                bad.write_text(text.replace("max_service_gap_us=100", ""))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(bad)
