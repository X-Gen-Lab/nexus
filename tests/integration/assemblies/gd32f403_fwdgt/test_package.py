"""Pin the exact F403 independent watchdog assembly and supply conditions."""
from pathlib import Path
import shutil
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class Gd32F403IndependentWatchdogTests(unittest.TestCase):
    def test_named_profile_selects_the_independent_watchdog(self):
        ir = configure.resolve_ir(ASSEMBLY)
        owner, = ir.controllers
        self.assertEqual((owner.controller, owner.kind, owner.mode),
                         ("FWDGT", "watchdog", "independent"))
        self.assertIn("nx_gd403_fwdgt_ops", bindings.emit(ir)[1])
        self.assertNotIn("controller:TIMER4", [claim.key for claim in ir.claims])

    def test_unreviewed_supply_part_clock_and_os_are_rejected(self):
        cases = (
            ("assembly.toml", 'watchdog_supply = "vdd-vdda-3300"', "",
             "Board hardware requirement for watchdog_supply"),
            ("board/board.json", "GD32F403ZET6", "GD32F403ZGT6",
             "no reviewed exact-part route"),
            ("assembly.toml", 'backend = "baremetal"', 'backend = "freertos"',
             "Outside the reviewed FreeRTOS"),
            ("assembly.toml", 'clock = "irc8"', 'clock = "hxtal"',
             "Unknown clock profile"),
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
