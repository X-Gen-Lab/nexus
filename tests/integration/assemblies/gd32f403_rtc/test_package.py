"""Resolve the F403 counter RTC independently of the F470 calendar."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure


FIXTURE = Path(__file__).resolve().parent


class Gd32F403RtcPackage(unittest.TestCase):
    def test_retained_backup_has_one_exact_production_owner(self):
        result = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertEqual(result.part, "GD32F403ZET6")
        self.assertEqual(result.provider_context.package.scope, "production")
        self.assertFalse(result.physical_qualified)
        self.assertEqual([(item.kind, item.controller, item.mode)
                          for item in result.controllers],
                         [("rtc", "RTC", "backup-adopt")])


    def test_counter_profile_reuses_the_exact_retained_backup_route(self):
        result = configure.resolve_ir(FIXTURE / "counter.toml")
        self.assertEqual(result.part, "GD32F403ZET6")
        self.assertEqual([(item.kind, item.controller, item.mode)
                          for item in result.controllers],
                         [("rtc", "RTC", "backup-adopt-counter")])
        self.assertFalse(result.physical_qualified)

    def test_rejects_other_mode_part_and_crystal_conflicts(self):
        cases = (
            ("backup-provision", {}, 'timeout_us = 12000\npoll_limit = 512'),
            ("adopt-retained", {}, 'allow_set = false\ntimeout_us = 12000\npoll_limit = 512'),
            ("backup-adopt", {"soc": "GD32F403VET6"}, ""),
            ("backup-adopt", {"clocks": {"lse_hz": 32000}}, ""),
            ("backup-adopt", {"reserved_resources": ["PC14"]}, ""),
            ("backup-adopt", {"reserved_resources": ["domain:backup"]}, ""),
        )
        config = (FIXTURE / "assembly.toml").read_text()
        original = json.loads((FIXTURE / "board/board.json").read_text())
        for mode, change, options in cases:
            with self.subTest(mode=mode, board=change), tempfile.TemporaryDirectory() as tmp:
                directory = Path(tmp)
                (directory / "board").mkdir()
                (directory / "board/board.json").write_text(json.dumps(original | change))
                assembly = directory / "assembly.toml"
                assembly.write_text(config.replace('mode = "backup-adopt"',
                                                   f'mode = "{mode}"\n{options}'))
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)


    def test_cannot_borrow_retained_alarm_or_tamper_pad_as_gpio(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        board["bindings"].append(
            {"id": "tamper", "controller": "GPIOC", "route": "pad-pc13"})
        source = (FIXTURE / "assembly.toml").read_text()
        source += '\n[gpio.tamper]\nbinding = "tamper"\nmode = "input"\n'
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "board").mkdir()
            (directory / "board/board.json").write_text(json.dumps(board))
            assembly = directory / "assembly.toml"
            assembly.write_text(source)
            with self.assertRaisesRegex(ValueError, "tamper has no reviewed exact-part route"):
                configure.resolve_ir(assembly)

    def test_retained_tamper_pin_conflicts_with_board_owner(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        board["reserved_resources"].append("PC13")
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "board").mkdir()
            (directory / "board/board.json").write_text(json.dumps(board))
            assembly = directory / "assembly.toml"
            assembly.write_bytes((FIXTURE / "assembly.toml").read_bytes())
            with self.assertRaisesRegex(ValueError, r"(?i)pc13"):
                configure.resolve_ir(assembly)


if __name__ == "__main__":
    unittest.main()
