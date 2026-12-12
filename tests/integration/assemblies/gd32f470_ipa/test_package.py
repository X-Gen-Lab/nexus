"""Select only the reviewed internal IPA route and its exact SRAM0 profile."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure.configure import resolve_ir

HERE = Path(__file__).resolve().parent


class IpaSelection(unittest.TestCase):
    def test_exact_polled_image_face(self):
        item = resolve_ir(HERE / "assembly.toml")
        self.assertEqual([(c.controller, c.kind, c.mode) for c in item.controllers],
                         [("IPA", "image", "polled-fill-copy")])
        self.assertFalse(item.physical_qualified)

    def test_separate_compose_mode(self):
        result = resolve_ir(HERE / "compose.toml")
        self.assertEqual([(c.controller, c.mode) for c in result.controllers],
                         [("IPA", "polled-compose")])
        self.assertFalse(result.physical_qualified)

    def test_separate_l8_mode(self):
        result = resolve_ir(HERE / "l8.toml")
        self.assertEqual([(c.controller, c.mode) for c in result.controllers],
                         [("IPA", "polled-indexed-l8")])
        self.assertFalse(result.physical_qualified)

    def test_unreviewed_part_or_irq_mode_is_rejected(self):
        board = json.loads((HERE / "board/board.json").read_text())
        with tempfile.TemporaryDirectory() as area:
            root = Path(area)
            (root / "board").mkdir()
            for part, mode in (("GD32F450VGT6", "polled-fill-copy"),
                               ("GD32F450VGT6", "polled-compose"),
                               ("GD32F450VGT6", "polled-indexed-l8"),
                               ("GD32F403ZET6", "polled-indexed-l8"),
                               ("GD32F470ZGT6", "irq-blit")):
                with self.subTest(part=part, mode=mode):
                    (root / "board/board.json").write_text(json.dumps(dict(board, soc=part)))
                    assembly = root / "assembly.toml"
                    assembly.write_text((HERE / "assembly.toml").read_text().replace("polled-fill-copy", mode))
                    with self.assertRaises(ValueError):
                        resolve_ir(assembly)
