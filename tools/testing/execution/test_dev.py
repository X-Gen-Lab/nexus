"""The development entry point must propagate real gate and tool failures."""

from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.dev import dev
sys.path.insert(0, str(dev.ROOT / "cmake/package"))
import package_source_sdk as source_sdk


class DeveloperCommandTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="developer dispatch ")
        self.addCleanup(directory.cleanup)
        build = Path(directory.name) / "build"
        selection = patch.object(dev, "command_build", return_value=build)
        selection.start()
        self.addCleanup(selection.stop)

    def test_check_runs_tdd_for_requested_preset_and_propagates_failure(self):
        with patch.object(dev, "execute", side_effect=[0, 7]) as execute:
            result = dev.main(["check", "--preset", "native-release"])
        self.assertEqual(result, 7)
        self.assertEqual(execute.call_args_list[1].args[0],
                         [dev.sys.executable, "scripts/ci/tdd_gate.py", "--all",
                          "--preset", "native-release"])

    def test_check_does_not_repeat_global_maintenance(self):
        with patch.object(dev, "execute", side_effect=[0, 6]) as execute:
            result = dev.main(["check"])
        self.assertEqual(result, 6)
        self.assertEqual(execute.call_count, 2)
        self.assertEqual(execute.call_args_list[0].args[0][1],
                         "scripts/ci/style_gate.py")
        self.assertEqual(execute.call_args_list[1].args[0][1],
                         "scripts/ci/tdd_gate.py")

    def test_style_failure_stops_before_contract_execution(self):
        with patch.object(dev, "execute", return_value=8) as execute:
            result = dev.main(["check"])
        self.assertEqual(result, 8)
        self.assertEqual(execute.call_count, 1)

    def probe(self, command, **kwargs):
        del kwargs
        if "cmake" in command[0]:
            output = "cmake version 3.31.6\n"
        elif "ninja" in command[0]:
            output = "1.13.2\n"
        else:
            output = "14.2.0\n"
        return subprocess.CompletedProcess(command, 0, output, "")

    def test_workflow_doctor_does_not_require_cmake_or_sdk(self):
        with patch.object(dev, "execute", return_value=0) as execute, \
                patch.object(dev, "workspace_identity") as identity:
            self.assertEqual(dev.main(["doctor", "--target", "workflows"]), 0)
        identity.assert_not_called()
        self.assertEqual(execute.call_args.args[0][1:3],
                         ["scripts/ci/lint_workflows.py", "--doctor"])

    def test_doctor_rejects_python_without_stdlib_toml(self):
        with patch.object(dev.sys, "version_info", (3, 10, 14)), \
                patch.object(dev.subprocess, "run", side_effect=self.probe), \
                redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            result = dev.main(["doctor"])
        self.assertEqual(result, 2)

    def test_doctor_reports_python_and_locked_tool_versions(self):
        output = io.StringIO()
        with patch.object(dev.subprocess, "run", side_effect=self.probe), \
                patch.object(dev, "executable", side_effect=lambda name: name), \
                patch.object(dev, "execute", return_value=0), \
                redirect_stdout(output), redirect_stderr(io.StringIO()):
            result = dev.main(["doctor"])
        self.assertEqual(result, 0)
        self.assertIn("Python:", output.getvalue())
        self.assertIn("tomllib", output.getvalue())

    def sdk_fixture(self, directory):
        root = Path(directory) / "share/nexus/src"
        (root / "dependencies").mkdir(parents=True)
        shutil.copyfile(dev.ROOT / "dependencies/environment.lock.json",
                        root / "dependencies/environment.lock.json")
        (root / ".nexus-source-sdk.json").write_text("{}")
        return root

    def test_doctor_verifies_sdk_before_reporting_tool_only_scope(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.sdk_fixture(directory)
            output = io.StringIO()
            with patch.object(dev, "ROOT", root), \
                    patch.object(source_sdk, "verify", return_value={
                        "source_revision": "a" * 40}) as verify, \
                    patch.object(dev, "executable",
                                 side_effect=lambda name: name), \
                    patch.object(dev.subprocess, "run",
                                 side_effect=self.probe), \
                    patch.object(dev, "execute", return_value=0) as execute, \
                    redirect_stdout(output), redirect_stderr(io.StringIO()):
                result = dev.main(["doctor"])
            self.assertEqual(result, 0)
            verify.assert_called_once_with(root)
            execute.assert_not_called()
            self.assertIn("Verified source SDK", output.getvalue())
            self.assertIn("governance materials are not packaged",
                          output.getvalue())

    def test_sdk_rejects_repository_only_commands_before_dispatch(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.sdk_fixture(directory)
            for command in (["matrix"], ["docs", "check"],
                            ["doctor", "--target", "docs"],
                            ["doctor", "--target", "workflows"]):
                with self.subTest(command=command), \
                        patch.object(dev, "ROOT", root), \
                        patch.object(source_sdk, "verify", return_value={
                            "source_revision": "a" * 40}), \
                        patch("tools.dev.native_matrix.main", return_value=0) \
                        as matrix, \
                        patch.object(dev, "execute", return_value=0) as execute, \
                        redirect_stdout(io.StringIO()), \
                        redirect_stderr(io.StringIO()) as errors:
                    self.assertEqual(dev.main(command), 2)
                    self.assertIn("development checkout", errors.getvalue())
                    execute.assert_not_called()
                    matrix.assert_not_called()

    def test_manifest_presence_cannot_bypass_full_sdk_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.sdk_fixture(directory)
            output = io.StringIO()
            with patch.object(dev, "ROOT", root), \
                    patch.object(dev.subprocess, "run",
                                 side_effect=self.probe), \
                    patch.object(dev, "execute", return_value=0) as execute, \
                    redirect_stdout(io.StringIO()), redirect_stderr(output):
                result = dev.main(["doctor"])
            self.assertEqual(result, 2)
            execute.assert_not_called()
            self.assertIn("source SDK identity", output.getvalue())

    def test_check_explicitly_requires_development_checkout(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.sdk_fixture(directory)
            output = io.StringIO()
            with patch.object(dev, "ROOT", root), \
                    patch.object(source_sdk, "verify", return_value={
                        "source_revision": "a" * 40}), \
                    patch.object(dev, "execute", return_value=0) as execute, \
                    redirect_stdout(io.StringIO()), redirect_stderr(output):
                result = dev.main(["check"])
            self.assertEqual(result, 2)
            execute.assert_not_called()
            self.assertIn("development checkout", output.getvalue())


class PrepareCommandTests(unittest.TestCase):
    def test_only_an_explicit_network_option_can_prepare_remote_sources(self):
        from tools.dev import dependencies
        with patch.object(dependencies, "prepare", return_value={"status": "ok"}) as prepare, \
                redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as failure:
            dependencies.main(["prepare", "--scope", "native", "--allow-net"])
        self.assertEqual(failure.exception.code, 2)
        prepare.assert_not_called()

    def test_explicit_dependency_scope_does_not_inject_a_default_preset(self):
        for scope in ("assembly", "native", "arm", "sdk"):
            for arguments in (["--scope", scope], ["--scope=" + scope]):
                with self.subTest(arguments=arguments), patch.object(
                        dev, "execute", return_value=7) as execute:
                    self.assertEqual(dev.main(["prepare", *arguments]), 7)
                self.assertEqual(execute.call_args.args[0], [
                    dev.sys.executable, "tools/dev/dependencies.py", "prepare",
                    *arguments])

    def test_preset_preparation_preserves_default_and_explicit_selection(self):
        for arguments, forwarded in (
                ([], ["--preset", "native-debug", "--scope", "preset"]),
                (["--preset", "stm32-qiming-baremetal"],
                 ["--preset", "stm32-qiming-baremetal", "--scope", "preset"]),
                (["--scope=preset", "--preset", "stm32-qiming-baremetal"],
                 ["--preset", "stm32-qiming-baremetal", "--scope=preset"])):
            with self.subTest(arguments=arguments), patch.object(
                    dev, "execute", return_value=0) as execute:
                self.assertEqual(dev.main(["prepare", *arguments]), 0)
            self.assertEqual(execute.call_args.args[0], [
                dev.sys.executable, "tools/dev/dependencies.py", "prepare",
                *forwarded])

    def test_explicit_preset_with_another_scope_rejects_before_execution(self):
        for scope in ("assembly", "native", "arm", "sdk"):
            with self.subTest(scope=scope), patch.object(
                    dev, "execute", return_value=0) as execute, \
                    redirect_stderr(io.StringIO()) as errors:
                result = dev.main(["prepare", "--scope", scope,
                                   "--preset", "native-debug"])
            self.assertEqual(result, 2)
            self.assertIn("--preset requires --scope preset", errors.getvalue())
            execute.assert_not_called()



if __name__ == "__main__":
    unittest.main()
