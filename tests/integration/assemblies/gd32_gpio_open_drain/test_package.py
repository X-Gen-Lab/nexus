"""The consumed electrical option reaches the existing static GPIO binding."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

FIXTURE = Path(__file__).resolve().parent


class Gd32OpenDrain(unittest.TestCase):
    def test_consumes_option_on_both_gpio_blocks(self):
        for part, symbol in (("f470", "GPIO_OTYPE_OD"),
                             ("f403", "GPIO_MODE_OUT_OD")):
            with self.subTest(part=part):
                result = configure.resolve_ir(FIXTURE / f"{part}.toml")
                item, = result.controllers
                self.assertEqual((item.kind, item.controller, item.mode),
                                 ("gpio", "GPIOE", "output"))
                self.assertEqual(item.options.output_type, "open-drain")
                self.assertIn(f".output_type = {symbol}", bindings.emit(result)[1])
                self.assertFalse(result.physical_qualified)

    def test_board_conflict_fails_and_unconstrained_default_stays_push_pull(self):
        for part, symbol in (("f470", "GPIO_OTYPE_PP"),
                             ("f403", "GPIO_MODE_OUT_PP")):
            with self.subTest(part=part), tempfile.TemporaryDirectory() as folder:
                base = Path(folder)
                board_dir = base / part
                board_dir.mkdir()
                board = json.loads((FIXTURE / part / "board.json").read_text())
                path = base / "assembly.toml"
                authored = (FIXTURE / f"{part}.toml").read_text()
                (board_dir / "board.json").write_text(json.dumps(board))
                path.write_text(authored.replace('output_type = "open-drain"',
                                                 'output_type = "push-pull"'))
                with self.assertRaisesRegex(configure.ConfigurationError,
                                            r"line.output_type"):
                    configure.resolve_ir(path)
                board["bindings"][0].pop("electrical")
                (board_dir / "board.json").write_text(json.dumps(board))
                path.write_text(authored.replace('output_type = "open-drain"\n', ""))
                result = configure.resolve_ir(path)
                self.assertIn(f".output_type = {symbol}", bindings.emit(result)[1])
