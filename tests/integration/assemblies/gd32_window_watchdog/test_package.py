"""Window watchdog software routes, execution modes and IRQ ownership."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


HERE = Path(__file__).resolve().parent
CONFIGURE = HERE.parents[3] / "tools/configure/configure.py"


class WindowSelection(unittest.TestCase):
    def configure(self, family, warning, changes=(), part=None):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board_name = family + "-board"
            board = project / board_name
            shutil.copytree(HERE / board_name, board)
            if part:
                file = board / "board.json"
                data = json.loads(file.read_text())
                data["soc"] = part
                file.write_text(json.dumps(data))
            name = family + ("-warning" if warning else "") + ".toml"
            authored = (HERE / name).read_text()
            for before, after in changes:
                authored = authored.replace(before, after)
            assembly = project / "assembly.toml"
            assembly.write_text(authored)
            output = project / "out"
            outcome = subprocess.run(
                [sys.executable, str(CONFIGURE), "--assembly", str(assembly),
                 "--output", str(output)], text=True, capture_output=True,
            )
            bindings = output / "bindings.c"
            return outcome, bindings.read_text() if bindings.is_file() else ""

    def test_both_exact_parts_emit_only_selected_prepare(self):
        for family in ("f403", "f470"):
            for warning in (False, True):
                with self.subTest(family=family, warning=warning):
                    outcome, source = self.configure(family, warning)
                    self.assertEqual(0, outcome.returncode, outcome.stderr)
                    entry = "nx_gd_window_prepare_warning(" if warning else "nx_gd_window_prepare("
                    self.assertIn(entry, source)
                    self.assertEqual(warning, "nx_gd_window_prepare_warning(" in source)

    def test_bounds_irq_and_exact_part_reject(self):
        mutations = (
            (False, [("window_ticks = 3", "window_ticks = 0")], None),
            (False, [("window_ticks = 3", "window_ticks = 63")], None),
            (True, [("window-early-warning", "window")], None),
            (True, [("calls_os = false", "calls_os = true")], None),
            (False, [('mode = "window"', 'mode = "window-early-warning"')], None),
            (False, [], "GD32F403VET6"),
        )
        for warning, changes, part in mutations:
            with self.subTest(changes=changes, part=part):
                outcome, _ = self.configure("f403", warning, changes, part)
                self.assertNotEqual(0, outcome.returncode)
                self.assertTrue(outcome.stderr)
        outcome, _ = self.configure("f470", False, part="GD32F450VGT6")
        self.assertNotEqual(0, outcome.returncode)


if __name__ == "__main__":
    unittest.main()
