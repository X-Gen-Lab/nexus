"""A late real source or index change must invalidate staged test evidence."""

from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from scripts.ci import tdd_gate


class StagedExecutionTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.build = self.root / "build" / "native-debug"
        self.binary = self.build / "bin" / "contract"
        self.binary.parent.mkdir(parents=True)
        self.binary.write_text("fixture executable\n")
        self.ordinary = self.binary.with_name("ordinary")
        self.ordinary.write_text("independent C fixture\n")
        (self.root / ".gitignore").write_text("build/\n")
        (self.root / "core").mkdir()
        (self.root / "core" / "state.c").write_text("int state;\n")
        (self.root / "CMakePresets.json").write_text(json.dumps({
            "version": 6,
            "configurePresets": [{
                "name": "native-debug",
                "binaryDir": "${sourceDir}/build/native-debug",
            }],
            "buildPresets": [{"name": "native-debug", "configurePreset": "native-debug"}],
            "testPresets": [{"name": "native-debug", "configurePreset": "native-debug"}],
        }))
        (self.build / "google-contracts.json").write_text(json.dumps({
            "schema": 1, "executables": [str(self.binary)], "standalone": [str(self.ordinary)],
        }))
        self.git("init", "-q")
        self.git("add", ".")

    def git(self, *arguments):
        return subprocess.run(["git", *arguments], cwd=self.root,
                              capture_output=True, text=True, check=True)

    def pipeline(self, mutation, arguments=None, fail_suite=None):
        self.tool_calls = []

        def execute(command, _environment, _log):
            if "--suite" in command:
                suite = command[command.index("--suite") + 1]
                self.tool_calls.append(suite)
                if suite == fail_suite:
                    raise ValueError("Explicit external tool-domain failure")
            if "--report" in command:
                report = Path(command[command.index("--report") + 1])
                report.write_text(json.dumps({"passed": 1}))
            elif "--gtest_list_tests" in command:
                return "Example.\n  Runs\n"
            elif "--show-only=json-v1" in command:
                return json.dumps({"tests": [
                    {"name": path.name, "command": [str(path)]} for path in (self.binary, self.ordinary)
                ]})
            elif "--output-junit" in command:
                report = Path(command[command.index("--output-junit") + 1])
                report.write_text(
                    '<testsuites tests="2" failures="0" errors="0" skipped="0">'
                    '<testsuite name="Native"><testcase name="contract"'
                    ' classname="Native"/><testcase name="ordinary"'
                    ' classname="Native"/></testsuite></testsuites>')
                google = Path(_environment["GTEST_OUTPUT"][4:])
                (google / (self.binary.name + ".xml")).write_text(
                    '<testsuites tests="1" failures="0" errors="0"'
                    ' disabled="0" name="AllTests"><testsuite'
                    ' name="Example" tests="1" failures="0" errors="0"'
                    ' skipped="0"><testcase name="Runs"'
                    ' classname="Example" status="run"'
                    ' result="completed"/></testsuite></testsuites>')
                mutation()
            return ""

        output = io.StringIO()
        with patch.object(tdd_gate, "ROOT", self.root), \
                patch.object(tdd_gate, "execute", side_effect=execute), \
                patch.dict(os.environ, {"PATH": os.environ["PATH"]}, clear=True), \
                redirect_stdout(output), redirect_stderr(output):
            result = tdd_gate.main(arguments if arguments is not None
                                   else ["--staged", "--all"])
        return result, output.getvalue()

    def assert_rejected(self, mutation):
        summary = self.build / "tdd" / "execution.json"
        summary.parent.mkdir(parents=True, exist_ok=True)
        summary.write_text('{"previous": "unrelated execution"}\n')
        reached = []

        def observed_mutation():
            reached.append(True)
            mutation()

        result, output = self.pipeline(observed_mutation)
        self.assertTrue(reached, "Fixture failed before the late mutation: " + output)
        self.assertEqual(result, 1, output)
        self.assertFalse(summary.exists(), output)

    def test_unchanged_real_index_can_accept_completed_tests(self):
        result, output = self.pipeline(lambda: None)
        self.assertEqual(result, 0, output)
        summary = self.build / "tdd" / "execution.json"
        self.assertEqual(json.loads(summary.read_text())["passed"], 1)
        self.assertCountEqual(self.tool_calls, tdd_gate.TOOL_SUITES)

    def test_first_tool_failure_stops_before_remaining_domains(self):
        first = next(reversed(tdd_gate.TOOL_SUITES))
        result, output = self.pipeline(lambda: None, fail_suite=first)
        self.assertEqual(result, 1, output)
        self.assertEqual(self.tool_calls, [first])
        self.assertFalse((self.build / "tdd" / "execution.json").exists())

    def assert_index_executed(self, arguments):
        result, output = self.pipeline(lambda: None, arguments)
        self.assertEqual(result, 0, output)
        summary = self.build / "tdd" / "execution.json"
        self.assertTrue(summary.is_file(), output)
        self.assertEqual(json.loads(summary.read_text())["passed"], 1)

    def commit_initial_index(self):
        self.git("-c", "user.name=Gate fixture", "-c",
                 "user.email=gate@example.invalid", "commit", "-qm",
                 "test: initialize staged execution fixture")

    def test_staged_source_executes_without_supplied_filenames(self):
        self.assert_index_executed(["--staged"])

    def test_supplied_docs_subset_cannot_hide_staged_source(self):
        self.assert_index_executed(["--staged", "README.md"])

    def test_renaming_source_to_documentation_keeps_the_deleted_source_side(self):
        self.commit_initial_index()
        self.git("mv", "core/state.c", "README.md")
        self.assertIn("core/state.c", tdd_gate.staged_paths(self.root))
        self.assert_index_executed(["--staged"])

    def test_staged_source_deletion_still_requires_execution(self):
        self.commit_initial_index()
        self.git("rm", "core/state.c")
        self.assert_index_executed(["--staged"])

    def test_index_filename_with_newline_remains_one_source_path(self):
        self.commit_initial_index()
        source = self.root / "core" / "line\nbreak.c"
        source.write_text("int unusual;\n")
        self.git("add", "--", "core/line\nbreak.c")
        self.assert_index_executed(["--staged"])

    def test_docs_only_real_index_skips_despite_supplied_source_argument(self):
        self.commit_initial_index()
        (self.root / "README.md").write_text("Documentation only\n")
        self.git("add", "README.md")
        result, output = self.pipeline(lambda: None,
                                       ["--staged", "core/state.c"])
        self.assertEqual(result, 0, output)
        self.assertIn("No staged behavioral changes", output)
        self.assertFalse((self.build / "tdd" / "execution.json").exists())

    def test_late_unstaged_source_change_rejects_new_summary(self):
        self.assert_rejected(lambda: (self.root / "core" / "state.c")
                             .write_text("int state = 1;\n"))

    def test_late_untracked_source_rejects_new_summary(self):
        def mutation():
            (self.root / "io").mkdir()
            (self.root / "io" / "late.c").write_text("int late;\n")

        self.assert_rejected(mutation)

    def test_late_staged_source_change_rejects_new_summary(self):
        initial = self.git("write-tree").stdout

        def mutation():
            (self.root / "core" / "state.c").write_text("int state = 1;\n")
            self.git("add", "core/state.c")
            self.assertNotEqual(self.git("write-tree").stdout, initial)
            self.assertEqual(self.git("diff", "--name-only").stdout, "")

        self.assert_rejected(mutation)


if __name__ == "__main__":
    unittest.main()
