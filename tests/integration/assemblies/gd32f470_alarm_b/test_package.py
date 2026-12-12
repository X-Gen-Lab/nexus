"""Check exact retained Alarm B routes through the normal resolver."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure

FIXTURE = Path(__file__).resolve().parent


class RetainedAlarmB(unittest.TestCase):
    def test_selected_mode_and_exact_provider(self):
        result = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertEqual(result.part, "GD32F470ZGT6")
        self.assertEqual([(item.kind, item.controller, item.mode)
                          for item in result.controllers],
                         [("rtc", "RTC", "retained-calendar-alarm")])
        self.assertFalse(result.physical_qualified)

    def test_rejects_wrong_crystal_and_other_part(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        for change in ({"clocks": {}}, {"clocks": {"lse_hz": 32000}},
                       {"clocks": {"lse_hz": 32768, "lse_bypass": True}},
                       {"soc": "GD32F470ZET6"},
                       {"reserved_resources": ["domain:backup"]}):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                (root / "board").mkdir()
                (root / "board/board.json").write_text(json.dumps(board | change))
                assembly = root / "app.toml"
                assembly.write_bytes((FIXTURE / "assembly.toml").read_bytes())
                with self.assertRaises(ValueError):
                    configure.resolve_ir(assembly)
