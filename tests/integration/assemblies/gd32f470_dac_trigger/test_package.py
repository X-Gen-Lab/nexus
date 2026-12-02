"""Static PA4 DAC and exclusive TIMER5 trigger scope."""
from pathlib import Path
import shutil
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

ASSEMBLY = Path(__file__).with_name("assembly.toml")


class Gd32F470TimerDac(unittest.TestCase):
    def test_triggered_face_not_dma_and_exclusive_timer(self):
        ir = configure.resolve_ir(ASSEMBLY)
        dac, = ir.controllers
        self.assertEqual((dac.controller, dac.kind, dac.mode),
                         ("DAC0", "dac", "triggered"))
        self.assertFalse(dac.dma)
        self.assertIn(("controller:TIMER5", "output"),
                      [(claim.key, claim.owner) for claim in ir.claims])
        self.assertIn("nx_gd32_dac_timer_ops", bindings.emit(ir)[1])

    def test_rejects_unreviewed_part_and_signal_options(self):
        cases = (
            ("board/board.json", "GD32F470ZGT6", "GD32F470ZIT6", "no reviewed exact-part route"),
            ("assembly.toml", "[1]", "[2]", "requires channels"),
            ("assembly.toml", "u12-right", "u8-right", "requires format"),
            ("assembly.toml", "timer5-trgo", "none", "requires trigger"),
            ("assembly.toml", '"triggered"', '"trigger-dma"', "Unsupported mode trigger-dma"),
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
