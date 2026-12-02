"""Resolve the F470 software board and reject unreviewed RMII wiring."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


class RmiiSelection(unittest.TestCase):
    def configuration(self, *, copied_part=None, clock="hxtal25-pll240",
                      wiring="dp83848-external-50mhz", mode="raw-rmii"):
        with tempfile.TemporaryDirectory() as temporary:
            project = Path(temporary)
            board_directory = HERE / "board"
            if copied_part:
                board_directory = project / "copied-board"
                shutil.copytree(HERE / "board", board_directory)
                board = board_directory / "board.json"
                data = json.loads(board.read_text())
                data["soc"] = copied_part
                board.write_text(json.dumps(data))
            relative = Path(os.path.relpath(board_directory, project)).as_posix()
            assembly = (HERE / "assembly.toml").read_text()
            for old, new in (
                ('board_package = "board"', f'board_package = "{relative}"'),
                ("hxtal25-pll240", clock),
                ("dp83848-external-50mhz", wiring),
                ("raw-rmii", mode),
            ):
                assembly = assembly.replace(old, new)
            authored = project / "assembly.toml"
            authored.write_text(assembly)
            return subprocess.run(
                [sys.executable, str(ROOT / "tools/configure/configure.py"),
                 "--assembly", str(authored), "--output", str(project / "out")],
                capture_output=True, text=True,
            )

    def test_exact_clocked_rmii(self):
        outcome = self.configuration()
        self.assertEqual(outcome.returncode, 0, outcome.stderr)

    def test_wrong_reference_clock_part_or_interface_rejects(self):
        for variation in (dict(clock="irc16"), dict(wiring="unknown"),
                          dict(copied_part="GD32F470ZIT6"), dict(mode="raw-mii")):
            with self.subTest(variation=variation):
                self.assertNotEqual(self.configuration(**variation).returncode, 0)

    def test_opt_in_counter_lookup_is_absent_from_raw_firmware(self):
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "out"
            for fixture, enabled in (("assembly.toml", False), ("counters.toml", True)):
                subprocess.run(
                    [sys.executable, str(ROOT / "tools/configure/configure.py"),
                     "--assembly", str(HERE / fixture), "--output", str(output)],
                    check=True, capture_output=True,
                )
                self.assertEqual("nx_factory_eth_counters_ref" in
                                 (output / "nexus_factory_strong.h").read_text(), enabled)
                self.assertEqual("s_nx_eth_counters_lan" in
                                 (output / "bindings.c").read_text(), enabled)

    def test_timestamp_mode_binds_a_separate_clock_domain_and_forbids_offload(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            assembly = HERE / "timestamp.toml"
            common = [sys.executable, str(ROOT / "tools/configure/configure.py")]
            output = root / "selected"
            subprocess.run([*common, "--assembly", str(assembly), "--output", str(output)],
                           check=True, capture_output=True)
            bindings = (output / "bindings.c").read_text()
            self.assertIn("nx_eth_frames_descriptor_t", bindings)
            self.assertIn(".clock_domain = 1u", bindings)
            self.assertNotIn("nx_eth_counters", bindings)
            authored = assembly.read_text().replace(
                'board_package = "board"', f'board_package = "{os.path.relpath(HERE / "board", root)}"'
            )
            extra = "checksum_offload = true"
            selected = root / "assembly.toml"
            selected.write_text(authored + "\n" + extra + "\n")
            outcome = subprocess.run([*common, "--assembly", str(selected),
                                      "--output", str(output)], capture_output=True, text=True)
            self.assertNotEqual(0, outcome.returncode)
            self.assertIn("offload", outcome.stderr.lower())

    def test_magic_packet_has_the_exact_rmii_and_event_line_scope(self):
        result = self.configuration(mode="raw-rmii-wum")
        self.assertEqual(0, result.returncode, result.stderr)
        wrong = self.configuration(mode="raw-rmii-wum", wiring="unknown")
        self.assertNotEqual(0, wrong.returncode)
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp) / "out"
            subprocess.run([sys.executable, str(ROOT / "tools/configure/configure.py"),
                            "--assembly", str(HERE / "wake.toml"), "--output", str(directory)],
                           check=True, capture_output=True)
            resolved = (directory / "resolved.json").read_text()
            self.assertIn("exti:line:19", resolved)

    def test_identical_board_id_does_not_grant_a_copied_package(self):
        result = self.configuration(copied_part="GD32F470ZGT6")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("fixed clock execution scope", result.stderr.lower())


if __name__ == "__main__":
    unittest.main()
