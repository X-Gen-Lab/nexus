"""Verify USBHS physical geometry, PHY selection, role and supply contracts."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure


class GdUsbHsTests(unittest.TestCase):
    fixture = Path(__file__).resolve().parent

    def test_both_phys_generate_exact_irq_power_and_geometry(self):
        for name, pins, hz, mode in (("internal", {"PB14", "PB15"}, 0, "device-hs-fs"),
                                     ("ulpi", {"PA5", "PA3", "PB0", "PB1", "PB10", "PB11",
                                               "PB12", "PB13", "PB5", "PC0", "PC2", "PC3"},
                                      60000000, "device-hs-ulpi")):
            with self.subTest(phy=name), TemporaryDirectory() as tmp:
                ir = configure.resolve_ir(self.fixture / (name + ".toml"))
                usb, = ir.controllers
                self.assertEqual((usb.controller, usb.mode), ("USBHS", mode))
                self.assertEqual(usb.options.ulpi_clock_hz, hz)
                self.assertEqual(usb.options.vbus_sensing, bool(hz))
                self.assertLessEqual({"pin:" + p for p in pins}, {c.key for c in ir.claims})
                configure.generate(ir, Path(tmp))
                bindings = (Path(tmp) / "bindings.c").read_text()
                self.assertIn("USBHS_IRQHandler", bindings)
                self.assertIn("nx_gd32_usbhs_configure", bindings)
                self.assertIn("1280U, 192U, 6U", bindings)
                self.assertNotIn("USBFS_IRQHandler", bindings)

    def test_wrong_power_mux_phy_clock_dma_refused(self):
        for name in ("internal", "ulpi"):
            raw = (self.fixture / (name + ".toml")).read_text()
            src = raw.replace(name + "-board", str(self.fixture / (name + "-board")))
            with TemporaryDirectory() as tmp:
                assembly = Path(tmp) / "bad.toml"
                for before, after in (
                        ("hxtal25-pll240", "irc16"),
                        ('electrical_handover="external-owner"', 'electrical_handover="automatic"'),
                        ("ulpi_clock_hz=60000000" if name == "ulpi" else "ulpi_clock_hz=0",
                         "ulpi_clock_hz=48000000"),
                        ("vbus_sensing=" + str(name == "ulpi").lower(),
                         "vbus_sensing=" + str(name != "ulpi").lower()),
                        ('[usb_device.fs]', '[usb_device.fs]\nengine="dma"'),
                        ('usb_power="', 'usb_power="unknown-'),
                        ("clock_timeout_us=100000", "clock_timeout_us=25000")):
                    with self.subTest(phy=name, change=after):
                        assembly.write_text(src.replace(before, after))
                        with self.assertRaises(ValueError):
                            configure.resolve_ir(assembly)

    def test_peripheral_uses_1280_words_and_refuses_overcommit(self):
        raw = (self.fixture / "ulpi.toml").read_text().replace(
            "ulpi-board", str(self.fixture / "ulpi-board"))
        with TemporaryDirectory() as tmp:
            p = Path(tmp) / "usb.toml"
            p.write_text(raw.replace("rx_fifo_words=192", "rx_fifo_words=1104"))
            configure.resolve_ir(p)
            p.write_text(raw.replace("rx_fifo_words=192", "rx_fifo_words=1105"))
            with self.assertRaisesRegex(ValueError, "FIFO"):
                configure.resolve_ir(p)
