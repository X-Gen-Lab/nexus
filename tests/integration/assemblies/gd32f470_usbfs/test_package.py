"""Exact GD32F470 USBFS EP0-only clock, PHY and board contract."""
from pathlib import Path
import shutil
import tempfile
import unittest

from tools.configure import configure


class Gd470UsbTests(unittest.TestCase):
    fixture = Path(__file__).resolve().parent

    def test_exact_assembly(self):
        ir = configure.resolve_ir(self.fixture / "assembly.toml")
        usb, = ir.controllers
        self.assertEqual((usb.controller, usb.kind, usb.mode), ("USBFS", "usb_device", "device-fs"))
        self.assertEqual((ir.clock["core_hz"], ir.clock["pll48_hz"]), (240000000, 48000000))
        claims = {item.key for item in ir.claims}
        self.assertTrue({"clock:USBFS48", "pin:PA11", "pin:PA12", "pin:PA9"}.issubset(claims))
        with tempfile.TemporaryDirectory() as tmp:
            configure.generate(ir, Path(tmp))
            source = (Path(tmp) / "bindings.c").read_text()
            self.assertIn("USBFS_IRQHandler", source)
            self.assertIn("nx_gd32_usbfs_configure", source)
            self.assertNotIn("nx_stm32", source)

    def test_rejects_fast_or_electrically_unreviewed_combinations(self):
        with tempfile.TemporaryDirectory() as tmp:
            project = shutil.copytree(self.fixture, Path(tmp) / "project")
            p = project / "assembly.toml"
            source = p.read_text().replace('board_package="board"', f'board_package="{self.fixture / "board"}"')
            for before, after in (("hxtal25-pll240", "irc16"), ('usb_power="bus-powered-isolated-pa9"', 'usb_power="unknown"'),
                                  ("vbus_sensing=false", "vbus_sensing=true"), ("100000", "44999"),
                                  ("max_packet=64", "max_packet=32"), ("device-fs", "device-hs-fs"),
                                  ("backend=\"baremetal\"", "backend=\"freertos\""),
                                  ("[usb_endpoint.control_out]", "[usb_endpoint.control_out]\nunused=3")):
                with self.subTest(change=after):
                    self.assertIn(before, source)
                    p.write_text(source.replace(before, after))
                    with self.assertRaises(configure.ConfigurationError):
                        configure.resolve_ir(p)
            with self.assertRaisesRegex(ValueError, "execution scope"):
                p.write_text(source.replace(str(self.fixture / "board"), str(project / "board")))
                configure.resolve_ir(p)
            p.write_text(source + '\n[usb_endpoint.data]\ncontroller="fs"\nnumber=1\ndirection="in"\n'
                         'transfer="bulk"\nmax_packet=64\nfifo_words=16\n')
            with self.assertRaisesRegex(ValueError, "endpoint set"):
                configure.resolve_ir(p)
