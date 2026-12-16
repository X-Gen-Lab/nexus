"""Exercise local dispatch against the actual CI worker inventory."""

import os
from pathlib import Path
import unittest
from unittest.mock import patch

from scripts.ci import verification
from tools.testing.run_tool_tests import CI_SUITES


class WorkerCommands(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = verification.ROOT / "build/a run with spaces"
        cls.rows = {row["id"]: row for row in
                    verification.obligations(verification.ROOT, profile="release")}

    def commands(self, worker, jobs=4, **changes):
        from scripts.ci.verification_commands import commands

        row = self.rows.get(worker, {"id": worker})
        return commands(verification.ROOT, self.work, {**row, **changes}, jobs)

    def test_worker_inventory_maps_to_real_offline_argv(self):
        env = dict(NEXUS_DOCS_TOOL_PREFIX=str(self.work / "doc tools"),
                   IDF_PATH=str(self.work / "idf"), IDF_COMPONENT_MANAGER="0",
                   IDF_TOOLS_PATH=str(self.work / "tools"))
        with patch.dict(os.environ, env), patch(
                "shutil.which", return_value=str(self.work / "compiler")):
            for worker in [*self.rows, "arm-empty"]:
                with self.subTest(worker=worker):
                    steps = self.commands(worker)
                    self.assertTrue(steps)
                    for argv in steps:
                        self.assertIsInstance(argv, list)
                        self.assertTrue(all(isinstance(a, str) for a in argv))
                        self.assertNotIn("--allow-network", argv)
                        for arg in argv:
                            if arg.endswith(".py"):
                                script = verification.ROOT / arg
                                self.assertTrue(script.is_file(), script)

    def test_assembly_uses_only_planned_digest_and_isolated_reports(self):
        destinations = set()
        for name, row in self.rows.items():
            if "cases" not in row:
                continue
            run, observe = self.commands(name)
            self.assertEqual(run[run.index("--digest") + 1], row["assembly"])
            folder = str(self.work / ("assemblies-" + name))
            for argv in (run, observe):
                self.assertEqual(argv[argv.index("--output") + 1], folder)
                self.assertEqual(argv[argv.index("--chunk") + 1], name)
            self.assertNotIn(folder, destinations)
            destinations.add(folder)
            with self.assertRaises(ValueError):
                self.commands(name, jobs=3)
        self.assertTrue(destinations)

    def test_native_schedule_and_developer_build_both_execute_contracts(self):
        for preset in ("native-debug", "native-release", "native-asan",
                       "native-tsan"):
            configure, build, test = self.commands(preset, jobs=2)
            self.assertIn("configure", configure)
            self.assertIn("scripts/ci/native_build.py", build)
            self.assertEqual(build[build.index("--parallel") + 1], "2")
            self.assertIn("--require-build-schedule", test)
            for step in (configure, build, test):
                self.assertEqual(step[step.index("--preset") + 1], preset)
        # Only standalone developer feedback can reuse a compatible Ninja tree.
        # The TDD runner still discovers and validates every Native case.
        feedback = self.commands("native-debug", profile="developer")
        self.assertEqual(len(feedback), 1)
        command, = feedback
        self.assertEqual(command[2:], ["scripts/ci/tdd_gate.py", "--preset",
                                       "native-debug", "--tools", "none"])

    def test_full_tools_and_sdk(self):
        steps = self.commands("tools") + self.commands("integration")
        suites = [cmd[cmd.index("--suite") + 1] for cmd in steps
                  if "--suite" in cmd]
        self.assertCountEqual(suites, CI_SUITES)
        self.assertEqual(suites, ["ci", "configure", "testing",
                                  "integration", "freertos"])
        self.assertFalse(any("--files" in cmd for cmd in steps))
        self.assertEqual(sum("doctor" in cmd for cmd in steps), 1)
        self.assertIn("tools/maintenance/compatibility.py", self.commands("integration")[0])
        sdk, wheel, robot = self.commands("sdk", jobs=1)
        self.assertIn("--all", sdk)
        self.assertIn("--no-index", wheel)
        self.assertIn("scripts/ci/robot_consumer.py", robot)
        self.assertEqual(robot[robot.index("--workers") + 1], "1")
        for option in ("--wheel", "--sdk-archive"):
            self.assertNotIn("*", robot[robot.index(option) + 1])
        self.assertEqual(robot[robot.index("--expected-revision") + 1],
                         sdk[sdk.index("--head") + 1])

    def test_analyzers_use_the_worker_budget_up_to_four_slots(self):
        for analyzer in ("tidy", "cppcheck"):
            for budget in (1, 2, 3, 4, 8):
                command, = self.commands(analyzer, jobs=budget)
                self.assertEqual(command[command.index("--parallel") + 1], str(min(budget, 4)))

    def test_locked_bilingual_site(self):
        with patch.dict(os.environ, NEXUS_DOCS_TOOL_PREFIX=str(self.work)):
            test, build = self.commands("docs")
        for command in (test, build):
            self.assertEqual(command[command.index("--tool-prefix") + 1],
                             str(self.work))
            self.assertEqual(Path(command[0]), self.work / "venv/bin/python")
        self.assertEqual(build[build.index("--mode") + 1], "verify")
        self.assertEqual(build[build.index("--language") + 1], "all")

    def test_hosted_selection_pins_and_budgets_each_real_image(self):
        profiles = ["esp-hosted/esp32c3/spi/report.json",
                    "esp-hosted/esp32s3/psram/report.json"]
        env = dict(IDF_PATH=str(self.work / "sdk"), IDF_COMPONENT_MANAGER="0",
                   IDF_TOOLS_PATH=str(self.work / "tools"))
        with patch.dict(os.environ, env), patch(
                "shutil.which", return_value=str(self.work / "compiler")):
            steps = self.commands("esp-hosted", reports=profiles)
            for invalid in ([], profiles * 2, ["../report.json"]):
                with self.assertRaises(ValueError):
                    self.commands("esp-hosted", reports=invalid)
        self.assertTrue(any("--archives" in cmd for cmd in steps))
        tools_path = str(verification.ROOT / "build/esp-hosted/tools-esp-idf.json")
        self.assertEqual([cmd[2:] for cmd in steps if "--suite" in cmd], [
            ["tools/testing/run_tool_tests.py", "--suite", "esp-idf", "--report", tools_path]])
        self.assertEqual([cmd[cmd.index("--tool-report") + 1] for cmd in steps
                          if "--budget" in cmd], [tools_path] * len(profiles))
        reports = [cmd[cmd.index("--output") + 1] for cmd in steps
                   if "--budget" in cmd]
        self.assertEqual(reports, [str(verification.ROOT / "build" / path)
                                   for path in profiles])
        defaults = [arg for cmd in steps for arg in cmd
                    if arg.startswith("-DSDKCONFIG_DEFAULTS=")]
        self.assertEqual(len(defaults), 1)
        self.assertTrue(defaults[0].endswith("psram.defaults"))

    def test_fail_closed_for_missing_or_unrecognized_inputs(self):
        for name in ("native-unknown", "provider-../a", "future"):
            with self.assertRaises(ValueError):
                self.commands(name, commands=[["untrusted"]])
        with self.assertRaises(ValueError):
            self.commands("tools", jobs=0)
        with self.assertRaises(ValueError):
            self.commands("tools", reports=self.rows["tools"]["reports"][:-1])
        with self.assertRaises(ValueError):
            self.commands("integration", reports=self.rows["tools"]["reports"])
        for reports in ([], ["future/report.json"]):
            with self.assertRaises(ValueError):
                self.commands("arch", reports=reports)
        with patch.dict(os.environ, {}, clear=True):
            with self.assertRaises(ValueError):
                self.commands("esp-hosted")
        with patch.dict(os.environ, NEXUS_DOCS_TOOL_PREFIX="relative"):
            with self.assertRaises(ValueError):
                self.commands("docs")
