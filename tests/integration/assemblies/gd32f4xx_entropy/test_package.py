"""Resolve the reviewed TRNG across six GD32F4xx families and reject F403."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure.configure import resolve_ir

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


class Gd32EntropySelection(unittest.TestCase):
    def test_exact_order_codes_share_the_reviewed_trng(self):
        parts = json.loads((ROOT / 'soc/gd32/gd32f4xx/facts/soc.json').read_text())['variants']
        board = json.loads((HERE / 'board/board.json').read_text())
        with tempfile.TemporaryDirectory() as temporary:
            area = Path(temporary)
            (area / 'board').mkdir()
            source = area / 'assembly.toml'
            source.write_text((HERE / 'assembly.toml').read_text())
            for part in parts:
                with self.subTest(part=part):
                    (area / 'board/board.json').write_text(json.dumps(dict(board, soc=part)))
                    result = resolve_ir(source)
                    self.assertEqual([(item.kind, item.mode) for item in result.controllers],
                                     [('entropy', 'rng-words')])
                    self.assertFalse(result.physical_qualified)
            absent = json.loads((ROOT / 'soc/gd32/gd32f403/facts/soc.json').read_text())['variants']
            source.write_text(source.read_text().replace('irc16', 'irc8'))
            for part in absent:
                with self.subTest(part=part):
                    (area / 'board/board.json').write_text(
                        json.dumps(dict(board, soc=part, soc_family='gd32f403')))
                    with self.assertRaisesRegex(ValueError, 'route|controller'):
                        resolve_ir(source)
