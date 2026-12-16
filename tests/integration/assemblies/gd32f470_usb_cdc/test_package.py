"""Resolve the public CDC port contract and supplier execution boundary."""
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


class GdCdcTests(unittest.TestCase):
    fixture = Path(__file__).resolve().parent
    board = (fixture.parent / "gd32f470_usbfs" / "board").resolve()

    def test_public_endpoints_and_source_admission(self):
        ir = configure.resolve_ir(self.fixture / "assembly.toml")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            configure.generate(ir, root)
            bindings = (root / "bindings.c").read_text()
            for port in ("data_out", "data_in", "notification"):
                self.assertIn(f"s_nx_device_{port}", bindings)
            self.assertIn("nx_usb_fs_activation_ops", bindings)
            self.assertNotIn("nx_stm32", bindings)
            assembly = root / "assembly.toml"
            src = (self.fixture / assembly.name).read_text().replace(
                "../gd32f470_usbfs/board", self.board.as_posix())
            for component in ("st-usb-device", "st-usb-host"):
                with self.subTest(component=component):
                    assembly.write_text(src.replace("schema=2", f'schema=2\ncomponents=["{component}"]'))
                    with self.assertRaisesRegex(ValueError, "SLA0044"):
                        configure.resolve_ir(assembly)
            for change in ("number=3", 'direction="out"'):
                with self.subTest(change=change):
                    head, tail = src.split("[usb_endpoint.notification]")
                    tail = tail.replace("number=2" if change == "number=3" else 'direction="in"', change)
                    assembly.write_text(head + "[usb_endpoint.notification]" + tail)
                    with self.assertRaises(ValueError):
                        configure.resolve_ir(assembly)
