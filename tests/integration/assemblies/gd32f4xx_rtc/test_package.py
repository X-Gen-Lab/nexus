"""Retained GD32F470 calendar admission through the production resolver."""
from pathlib import Path
import json
import tempfile
import unittest

from tools.configure import configure


FIXTURE = Path(__file__).resolve().parent


class Gd32RetainedCalendarPackage(unittest.TestCase):
    def test_adopts_only_exact_commissioned_crystal_profile(self):
        selected = configure.resolve_ir(FIXTURE / "assembly.toml")
        self.assertEqual(selected.part, "GD32F470ZGT6")
        self.assertEqual(selected.provider_context.package.scope, "production")
        self.assertFalse(selected.physical_qualified)
        self.assertEqual([(item.kind, item.controller, item.mode)
                          for item in selected.controllers],
                         [("rtc", "RTC", "adopt-retained")])

    def test_rejects_periodic_wakeup(self):
        self._reject("periodic_wakeup=true")

    def test_rejects_clock_bypass(self):
        self._reject("lse_bypass=true", {"clocks": {"lse_hz": 32768,
                                                   "lse_bypass": True}})

    def test_rejects_missing_crystal(self):
        self._reject(board_edit={"clocks": {}})

    def test_rejects_wrong_crystal_frequency(self):
        self._reject(board_edit={"clocks": {"lse_hz": 32000}})

    def test_rejects_oscillator_pad_conflict(self):
        self._reject(board_edit={"reserved_resources": ["PC14"]})

    def test_rejects_retained_marker_conflict(self):
        self._reject(board_edit={"reserved_resources": ["backup:BKP0"]})

    def test_rejects_other_density(self):
        self._reject(board_edit={"soc": "GD32F470ZKT6"})

    def test_rejects_empty_domain_provisioning(self):
        self._reject('initial={ year=26, month=3, day=1, weekday=1, '
                     'hour=1, minute=2, second=3 }', mode="provision-empty")

    def _reject(self, option="", board_edit=None, mode="adopt-retained"):
        board = json.loads((FIXTURE / "board/board.json").read_text())
        board.update(board_edit or {})
        source = (FIXTURE / "assembly.toml").read_text().replace(
            'mode="adopt-retained"', 'mode="' + mode + '"')
        with tempfile.TemporaryDirectory(prefix="gd32-retained-reject-") as area:
            root = Path(area)
            (root / "board").mkdir()
            (root / "board/board.json").write_text(json.dumps(board))
            assembly = root / "assembly.toml"
            assembly.write_text(source + "\n" + option + "\n")
            with self.assertRaises(ValueError):
                configure.resolve_ir(assembly)


if __name__ == "__main__":
    unittest.main()
