"""F470 host role owns physical PB5 independently of the ordinary two-wire route."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure.configure import resolve_ir

HERE = Path(__file__).resolve().parent


class SmbusHost(unittest.TestCase):
    def test_explicit_host_rejects_conflicts_and_unreviewed_parts(self):
        board = json.loads((HERE / 'board/board.json').read_text())
        assembly = (HERE / 'assembly.toml').read_text()
        self.assertEqual(resolve_ir(HERE / 'assembly.toml').controllers[0].mode, 'smbus-host-poll')
        for part, reserved, route, mode, accepted in (
            ('GD32F470ZGT6', ['PB5'], 'i2c0-smbus-pb5-pb6-pb7', 'smbus-host-poll', False),
            ('GD32F470ZGT6', ['PB5'], 'i2c0-pb6-pb7', 'poll-messages', True),
            ('GD32F470ZGT6', [], 'i2c0-pb6-pb7', 'smbus-host-poll', False),
            ('GD32F450VGT6', [], 'i2c0-smbus-pb5-pb6-pb7', 'smbus-host-poll', False),
            ('GD32F403ZET6', [], 'i2c0-smbus-pb5-pb6-pb7', 'smbus-host-poll', True),
            ('GD32F403ZET6', ['PB5'], 'i2c0-smbus-pb5-pb6-pb7', 'smbus-host-poll', False),
            ('GD32F403VET6', [], 'i2c0-smbus-pb5-pb6-pb7', 'smbus-host-poll', False),
            ('GD32F403ZET6', [], 'i2c0-pb6-pb7', 'smbus-host-poll', False)):
            with self.subTest(part=part, reserved=reserved, route=route, mode=mode), tempfile.TemporaryDirectory() as d:
                root = Path(d)
                (root / 'board').mkdir()
                pkg = dict(board, soc=part, soc_family='gd32f403' if part.startswith('GD32F403') else 'gd32f4xx',
                           reserved_resources=reserved, bindings=[dict(board['bindings'][0], route=route)])
                (root / 'board/board.json').write_text(json.dumps(pkg))
                config = root / 'assembly.toml'
                config.write_text(assembly.replace('smbus-host-poll', mode).replace('irc16', 'irc8' if part.startswith('GD32F403') else 'irc16'))
                if accepted:
                    self.assertEqual(resolve_ir(config).controllers[0].mode, mode)
                else:
                    with self.assertRaises(ValueError):
                        resolve_ir(config)
