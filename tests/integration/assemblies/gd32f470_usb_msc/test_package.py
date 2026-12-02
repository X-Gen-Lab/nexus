"""Resolve a four-direction FS profile for the MSC software fixture."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools.configure import configure


class MscProfileTest(unittest.TestCase):
    def test_exact_pio_pair_and_activation_faces(self):
        config = Path(__file__).with_name("assembly.toml")
        profile = configure.resolve_ir(config)
        self.assertFalse(profile.physical_qualified)
        with TemporaryDirectory() as destination:
            configure.generate(profile, Path(destination))
            bindings = (Path(destination) / "bindings.c").read_text()
            self.assertIn("nx_usb_fs_activation_ops", bindings)
            for name in ("control_in", "control_out", "data_in", "data_out"):
                self.assertIn(f"s_nx_device_{name}", bindings)
            self.assertNotIn("notification", bindings)
            self.assertNotIn("nx_st_usb", bindings)

    def test_fs_bulk_pair_is_not_advertised_on_the_other_controller(self):
        hs = Path(__file__).with_name("assembly.toml").parent.parent / "gd32f470_usbhs"
        source = (hs / "internal.toml").read_text().split("[usb_endpoint.notification]")[0]
        source = source.replace('"internal-board"', f'"{(hs / "internal-board").resolve()}"')
        with TemporaryDirectory() as destination:
            config = Path(destination) / "assembly.toml"
            config.write_text(source)
            with self.assertRaisesRegex(ValueError, "complete reviewed"):
                configure.resolve_ir(config)
