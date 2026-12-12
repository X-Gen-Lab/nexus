"""GD32F470 fixed-host channel, switch, PHY and clock admission."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from tools.configure import configure


class GdHostTests(unittest.TestCase):
    fixture = Path(__file__).resolve().parent

    def test_host_and_explicit_switch_claims(self):
        for name in ("internal", "ulpi", "fs"):
            ir = configure.resolve_ir(self.fixture / (name + ".toml"))
            usb, = ir.controllers
            controller = "USBFS" if name == "fs" else "USBHS"
            self.assertEqual((usb.kind, usb.controller), ("usb_host", controller))
            self.assertEqual(usb.options.channel_count, 2)
            keys = {claim.key for claim in ir.claims}
            self.assertLessEqual({"pin:PD0", "pin:PD1", "pin:PD2"}, keys)
            if name == "fs":
                self.assertLessEqual({"pin:PD3", "pin:PA11", "pin:PA12", "clock:USBFS48"}, keys)
            else:
                self.assertIn("clock:USBHS", keys)
            with TemporaryDirectory() as directory:
                configure.generate(ir, Path(directory))
                c = (Path(directory) / "bindings.c").read_text()
                self.assertIn("nx_gd32_usb_host_configure", c)
                self.assertIn(controller + "_IRQHandler", c)
                self.assertNotIn("nx_gd32_usbhs_configure", c)
                self.assertNotIn("nx_stm32", c)

    def test_unreviewed_clocks_channels_supplies_and_fifos(self):
        for name in ("internal", "ulpi", "fs"):
            board = name + "-board"
            src = (self.fixture / (name + ".toml")).read_text().replace(board, str(self.fixture / board))
            with TemporaryDirectory() as directory:
                assembly = Path(directory) / "bad.toml"
                for before, after in (
                        ("hxtal25-pll240", "irc16"),
                        ('engine="pio"', 'engine="dma"'),
                        ("channel_count=2", "channel_count=3"),
                        ("channel_count=2", "channel_count=2\npipe_channels=[1,1]"),
                        ("tps2553-tps3700-pd0-pd1-pd2-pd3" if name == "fs" else "current-limited-5v-pd0-pd1-pd2", "unknown"),
                        ("ulpi_clock_hz=60000000" if name == "ulpi" else "ulpi_clock_hz=0",
                         "ulpi_clock_hz=48000000"),
                        ("init_timeout_us=200000", "init_timeout_us=20000"),
                        ("rx_fifo_words=128", "rx_fifo_words=1200")):
                    with self.subTest(phy=name, change=after):
                        self.assertIn(before, src)
                        assembly.write_text(src.replace(before, after))
                        with self.assertRaises(ValueError):
                            configure.resolve_ir(assembly)
                assembly.write_text(src.replace("channel_count=2", "channel_count=2\npipe_channels=[1,0]"))
                ir = configure.resolve_ir(assembly)
                configure.generate(ir, Path(directory))
                self.assertIn("s_nx_usb_pipe_channels_link", (Path(directory) / "bindings.c").read_text())

    def test_fs_rejects_hs_core_bulk_and_the_321st_fifo_word(self):
        src = (self.fixture / "fs.toml").read_text().replace("fs-board", str(self.fixture / "fs-board"))
        with TemporaryDirectory() as directory:
            assembly = Path(directory) / "bad.toml"
            for before, after in (
                    ('mode="host-fs"', 'mode="host-hs-fs"'),
                    ('mode="host-fs"', 'mode="host-fs-bulk"'),
                    ("periodic_fifo_words=96", "periodic_fifo_words=97"),
                    ("tps2553-tps3700-pd0-pd1-pd2-pd3", "current-limited-5v-pd0-pd1-pd2")):
                with self.subTest(change=after):
                    assembly.write_text(src.replace(before, after))
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)
