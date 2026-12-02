"""The external GD32F403 package reference owns exactly one 12-bit PC0 input."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent


class Gd403AdcPackage(unittest.TestCase):
    def test_exact_package_without_physical_qualification(self):
        config = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertFalse(config.physical_qualified)
        self.assertEqual([(c.controller, c.mode) for c in config.controllers],
                         [("ADC0", "single-shot")])

    def test_other_channels_samples_references_resolution_or_package_conflict(self):
        source = (FIXTURE / "assembly.toml").read_text()
        board = json.loads((FIXTURE / "board/board.json").read_text())
        for old, new, edit in (("[10]", "[9]", {}), ("[7]", "[6]", {}),
                               ("3300", "2600", {}), ("12", "10", {}),
                               ("single-shot", "trigger-dma", {}),
                               ("", "", {"soc": "GD32F403VET6"}),
                               ("", "", {"reserved_resources": ["PC0"]})):
            with self.subTest(change=(old, new, edit)), tempfile.TemporaryDirectory() as area:
                path = Path(area)
                (path / "board").mkdir()
                (path / "board/board.json").write_text(json.dumps({**board, **edit}))
                assembly = path / "assembly.toml"
                assembly.write_text(source.replace(old, new) if old else source)
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)
