"""Select the exact opt-in retained smooth calibration owner."""
import json
from pathlib import Path
import tempfile
import unittest

from tools.configure import configure
from tools.configure.generation import bindings

FIXTURE = Path(__file__).resolve().parent


class F470SmoothRtc(unittest.TestCase):
    def test_exact_slice_emits_only_the_smooth_owner(self):
        resolved = configure.resolve_ir(FIXTURE / "assembly.toml")
        item, = resolved.controllers
        self.assertEqual(resolved.part, "GD32F470ZGT6")
        self.assertFalse(resolved.physical_qualified)
        self.assertEqual((item.kind, item.controller, item.mode),
                         ("rtc", "RTC", "retained-calendar-smooth"))
        source = bindings.emit(resolved)[1]
        for symbol in ("nx_gd470_smooth_prepare", "nx_gd470_smooth_close",
                       "nx_gd470_smooth_rtc_ops"):
            self.assertIn(symbol, source)
        for symbol in ("nx_gd470_alarm_prepare", "nx_gd470_rtc_prepare",
                       "RTC_HRFC"):
            self.assertNotIn(symbol, source)

    def test_rejects_wrong_source_part_and_backup_owner(self):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        assembly = (FIXTURE / "assembly.toml").read_text()
        for change in (
                {"soc": "GD32F470ZET6"},
                {"clocks": {"lse_hz": 32000}},
                {"clocks": {"lse_hz": 32768, "lse_bypass": True}},
                {"reserved_resources": ["domain:backup"]}):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as folder:
                root = Path(folder)
                (root / "board").mkdir()
                (root / "board/board.json").write_text(json.dumps(board | change))
                path = root / "assembly.toml"
                path.write_text(assembly)
                with self.assertRaises(configure.ConfigurationError):
                    configure.resolve_ir(path)
