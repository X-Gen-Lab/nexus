"""Actual unittest result state determines acceptance of tool regressions."""

from contextlib import redirect_stderr
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import patch

from tools.testing.run_tool_tests import execute, ROOT
from tools.testing import run_tool_tests


class ToolRunnerTests(unittest.TestCase):
    def copy_cli(self, root):
        for name in ("testing/run_tool_tests.py", "testing/module_workers.py",
                     "dev/process.py", "dev/build_lock.py"):
            target = root / "tools" / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / "tools" / name, target)
        return root / "tools/testing/run_tool_tests.py"

    def test_module_paths_reject_globs_and_case_selections(self):
        for name in ("tools/testing/test_[a].py", "tools/testing/test_a?.py",
                     "tools/testing/test_a*.py", "tools/testing/test_a.py::Case"):
            with self.subTest(path=name):
                self.assertIsNone(run_tool_tests.module_domain(name))

    def test_nested_module_paths_belong_to_their_declared_domain(self):
        self.assertEqual(run_tool_tests.module_domain(
            "tools/testing/sdk/test_manifest.py"), "testing")
        self.assertEqual(run_tool_tests.module_domain(
            "tests/integration/sdk/test_manifest.py"), "integration")
        for name in ("/tools/testing/test_a.py", "tools/testing/../test_a.py",
                     "tools/testing/group-name/test_a.py",
                     "tools/testing/./test_a.py"):
            with self.subTest(path=name):
                self.assertIsNone(run_tool_tests.module_domain(name))

    def test_commit_files_run_the_complete_module_without_other_modules(self):
        with tempfile.TemporaryDirectory(prefix="commit tools ") as name:
            root = Path(name)
            directory = root / "tools/testing"
            directory.mkdir(parents=True)
            selected = directory / "test_selected.py"
            selected.write_text(
                "import unittest\nclass Selected(unittest.TestCase):\n"
                "    def test_first(self): pass\n"
                "    def test_second(self): pass\n")
            (directory / "test_unselected.py").write_text(
                "raise RuntimeError('unselected module must not load')\n")
            runner = self.copy_cli(root)
            report = root / "commit.json"
            command = [sys.executable, "-B", str(runner), "--suite", "testing",
                       "--files", "tools/testing/test_selected.py",
                       "--report", str(report)]
            result = subprocess.run(command, capture_output=True, text=True,
                                    timeout=30, check=False)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            record = json.loads(report.read_text())
            self.assertEqual(record["executed"], 2)
            self.assertEqual(record["scope"], "commit-tools")
            self.assertFalse(record["qualification"])
            self.assertEqual(record["files"], ["tools/testing/test_selected.py"])
            (directory / "test_glob_a.py").write_text(selected.read_text())
            (directory / "test_glob_[a].py").write_text(
                "raise RuntimeError('literal glob module must not execute')\n")
            invalid = list(command)
            invalid[invalid.index("--files") + 1] = "tools/testing/test_glob_[a].py"
            result = subprocess.run(invalid, capture_output=True, text=True,
                                    timeout=30, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(report.exists())
            selected.write_text(selected.read_text().replace(
                "def test_second(self): pass", "def test_second(self): self.fail('changed')"))
            result = subprocess.run(command, capture_output=True, text=True,
                                    timeout=30, check=False)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(report.exists())

    def test_documentation_directory_uses_complete_execution_admission(self):
        fixture = unittest.TestSuite([unittest.FunctionTestCase(lambda: None)])
        with patch("unittest.TestLoader.discover", return_value=fixture) as discover, \
                redirect_stderr(io.StringIO()):
            record = run_tool_tests.execute_directory(ROOT / "tools/documentation",
                                                       "documentation")
        self.assertEqual(record["executed"], 1)
        self.assertEqual(record["status"], "passed")
        self.assertEqual(Path(discover.call_args.args[0]), ROOT / "tools/documentation")
        self.assertEqual(set(run_tool_tests.discover_modules("documentation")), {
            p.relative_to(ROOT).as_posix()
            for p in (ROOT / "tools/documentation").rglob("test_*.py")})

    def test_independent_inventory_distinguishes_reused_fixtures_from_cases(self):
        discovered = run_tool_tests.discover_cases("integration")
        self.assertEqual(set(discovered), set(run_tool_tests.discover_modules("integration")))
        helper = "tests/integration/resources/test_evidence_support.py"
        self.assertEqual([path for path, ids in discovered.items() if not ids], [helper])
        self.assertIn("assemblies.gd32_family_matrix.test_family_matrix.ExactPartMatrixTests."
                      "test_linker_uses_code_area_and_fmc_keeps_physical_capacity",
                      discovered["tests/integration/assemblies/gd32_family_matrix/test_family_matrix.py"])
        names = [case for ids in discovered.values() for case in ids]
        self.assertEqual(len(names), len(set(names)))
        with self.assertRaises(ValueError):
            run_tool_tests.discover_cases("unknown")

    def run_fixture(self, tests):
        with patch("unittest.TestLoader.discover", return_value=tests), \
                redirect_stderr(io.StringIO()):
            return execute("testing")

    def test_ci_discovers_its_real_maintained_directory(self):
        tests = unittest.TestSuite([unittest.FunctionTestCase(lambda: None)])
        with patch("unittest.TestLoader.discover", return_value=tests) as discover, \
                redirect_stderr(io.StringIO()):
            result = execute("ci")
        self.assertEqual(result["executed"], 1)
        self.assertEqual(Path(discover.call_args.args[0]), ROOT / "scripts/ci")

    def test_ci_only_domains_discover_their_complete_maintained_directories(self):
        tests = unittest.TestSuite([unittest.FunctionTestCase(lambda: None)])
        with patch("unittest.TestLoader.discover", return_value=tests) as discover, \
                redirect_stderr(io.StringIO()):
            result = execute("freertos")
        self.assertEqual(result["executed"], 1)
        self.assertEqual(Path(discover.call_args.args[0]), ROOT / "os/freertos")
        for scope in ("integration", "freertos"):
            self.assertNotIn(scope, run_tool_tests.SUITES)
        expected = {p.relative_to(ROOT).as_posix()
                    for p in (ROOT / "tests/integration").rglob("test_*.py")}
        self.assertEqual(set(run_tool_tests.discover_modules("integration")), expected)

    def test_full_integration_reconciles_package_and_standalone_entry_points(self):
        with tempfile.TemporaryDirectory(prefix="integration inventory ") as name:
            root = Path(name)
            runner = self.copy_cli(root)
            directory = root / "tests/integration"
            directory.mkdir(parents=True)
            (root / "tests/__init__.py").touch()
            registry = directory / "__init__.py"
            source = ("import unittest\nclass Consumer(unittest.TestCase):\n"
                      "    def test_link(self): pass\n")
            entries = ("left/test_link.py", "right/test_link.py")
            fixtures = "SUPPORT_MODULES = ('owned/test_helper.py',)\n"
            for entry in ("owned/test_link.py", *entries):
                path = directory / entry
                path.parent.mkdir()
                path.write_text(source)
            (directory / "owned/__init__.py").touch()
            (directory / "owned/test_helper.py").write_text("def helper(): pass\n")
            registry.write_text(fixtures + f"STANDALONE_MODULES = {entries!r}\n")
            report = root / "execution.json"
            command = [sys.executable, "-B", str(runner), "--suite", "integration",
                       "--jobs", "2", "--report", str(report)]
            result = subprocess.run(command, capture_output=True, text=True,
                                    cwd=root, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            record = json.loads(report.read_text())
            self.assertEqual(record["discovered"], 3)
            expected = {f"tests/integration/{name}/test_link.py":
                        [f"{name}.test_link.Consumer.test_link"]
                        for name in ("owned", "left", "right")}
            expected["tests/integration/owned/test_helper.py"] = []
            self.assertEqual(record["case_ids"], expected)
            script = ("import json; from tools.testing.run_tool_tests import execute; "
                      "print(json.dumps(execute('integration')))")
            direct = subprocess.run(
                [sys.executable, "-B", "-c", script],
                cwd=root, capture_output=True, text=True, timeout=30)
            self.assertEqual(direct.returncode, 0, direct.stdout + direct.stderr)
            self.assertEqual(json.loads(direct.stdout)["case_ids"],
                             sorted(case for ids in expected.values() for case in ids))
            for invalid in (entries[:1], entries * 2, entries + ("missing.py",),
                            entries + ("owned/test_link.py",)):
                with self.subTest(registry=invalid):
                    registry.write_text(fixtures + f"STANDALONE_MODULES = {invalid!r}\n")
                    report.write_text('{"status":"passed"}')
                    result = subprocess.run(command, capture_output=True, text=True,
                                            cwd=root, timeout=30)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertFalse(report.exists())
            registry.write_text(fixtures + f"STANDALONE_MODULES = {entries!r}\n")
            for body in ("", "import os\nos._exit(0)\n",
                         source.replace("pass", "self.skipTest('no fixture')")):
                with self.subTest(body=body):
                    (directory / entries[0]).write_text(body)
                    result = subprocess.run(command, capture_output=True, text=True,
                                            cwd=root, timeout=30)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertFalse(report.exists())

    def test_ci_only_domain_uses_real_cli_and_fresh_nonzero_report(self):
        with tempfile.TemporaryDirectory(prefix="tool domain ") as name:
            root = Path(name)
            tests = root / "os/freertos"
            tests.mkdir(parents=True)
            (tests / "test_fixture.py").write_text(
                "import unittest\n"
                "class Domain(unittest.TestCase):\n"
                "    def test_complete(self):\n"
                "        self.assertEqual(2 + 2, 4)\n")
            runner = self.copy_cli(root)
            report = root / "execution.json"
            report.write_text('{"stale": true}\n')
            command = [sys.executable, "-B", str(runner), "--suite",
                       "freertos", "--report", str(report)]
            completed = subprocess.run(command, capture_output=True,
                                       text=True, timeout=30, check=False)
            self.assertEqual(completed.returncode, 0,
                             completed.stdout + completed.stderr)
            record = json.loads(report.read_text())
            self.assertEqual(record.pop("workers"), 1)
            self.assertEqual(set(record.pop("modules")),
                             {"os/freertos/test_fixture.py"})
            self.assertEqual(record.pop("case_ids"), {
                "os/freertos/test_fixture.py": ["test_fixture.Domain.test_complete"]})
            durations = record.pop("module_durations_seconds")
            self.assertEqual(set(durations), {"os/freertos/test_fixture.py"})
            self.assertGreaterEqual(record.pop("duration_seconds"), max(durations.values()))
            slowest = record.pop("slowest_tests")
            self.assertEqual(len(slowest), 1)
            self.assertIn("test_complete", slowest[0]["test"])
            self.assertGreaterEqual(slowest[0]["duration_seconds"], 0)
            self.assertEqual(record, {
                "suite": "freertos", "discovered": 1, "executed": 1,
                "skipped": 0, "failures": 0, "errors": 0,
                "expected_failures": 0, "unexpected_successes": 0,
                "status": "passed", "scope": "full-tool-domain",
                "qualification": False})

    def test_hosted_tools_are_independent_of_regular_ci_domains(self):
        self.assertNotIn("esp-idf", run_tool_tests.CI_SUITES)
        cases = run_tool_tests.discover_cases("esp-idf")
        self.assertEqual(set(cases), set(run_tool_tests.discover_modules("esp-idf")))
        self.assertIn("test_identity.IdentityTests.test_exact_pins",
                      cases["tools/esp_idf/test_identity.py"])
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            runner = self.copy_cli(root)
            directory = root / "tools/esp_idf"
            directory.mkdir()
            for item in ("test_generate", "test_identity"):
                (directory / (item + ".py")).write_text(
                    "import unittest\nclass Hosted(unittest.TestCase):\n"
                    "    def test_run(self): pass\n")
            report = root / "hosted.json"
            command = [sys.executable, "-B", str(runner), "--suite", "esp-idf",
                       "--report", str(report)]
            result = subprocess.run(command, cwd=root, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            record = json.loads(report.read_text())
            self.assertEqual(record["scope"], "full-tool-domain")
            self.assertEqual(record["case_ids"], [
                "test_generate.Hosted.test_run", "test_identity.Hosted.test_run"])
            rejected = subprocess.run(command + ["--files", "tools/esp_idf/test_identity.py"],
                                      cwd=root, capture_output=True, timeout=30)
            self.assertNotEqual(rejected.returncode, 0)
            self.assertFalse(report.exists())

    def test_worker_reads_utf8_assembly_input_independent_of_host_locale(self):
        with tempfile.TemporaryDirectory(prefix="tool input ") as name:
            root = Path(name)
            runner = self.copy_cli(root)
            directory = root / "tools/testing"
            (root / "board.json").write_text('{"name":"电源"}', encoding="utf-8")
            for entry in ("test_a.py", "test_b.py"):
                (directory / entry).write_text(
                    "import json, os, unittest\nfrom pathlib import Path\n"
                    "class Assembly(unittest.TestCase):\n"
                    "    def test_board(self):\n"
                    "        board = json.loads(Path('board.json').read_text())\n"
                    "        self.assertEqual(board['name'], '\\u7535\\u6e90')\n"
                    "        self.assertEqual(os.environ['PYTHONUTF8'], '0')\n")
            report = root / "execution.json"
            env = dict(os.environ, LC_ALL="C", PYTHONUTF8="0",
                       PYTHONCOERCECLOCALE="0", NEXUS_BUILD_JOBS="2")
            for jobs in ("1", "2"):
                with self.subTest(jobs=jobs):
                    result = subprocess.run([sys.executable, "-B", str(runner),
                        "--suite", "testing", "--jobs", jobs, "--report", str(report)],
                        capture_output=True, cwd=root, timeout=30, env=env)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(json.loads(report.read_text())["executed"], 2)

    def test_worker_counts_are_checked_before_pool_addition(self):
        from types import SimpleNamespace
        from tools.testing import module_workers

        name = "os/freertos/test_m7_integer_overlay.py"
        record = dict(suite="freertos", status="passed", files=[name],
                      discovered=1, executed=1, skipped=0, errors=0, failures=0,
                      unexpected_successes=0, expected_failures=0, slowest_tests=[],
                      case_ids=["test_m7_integer_overlay.Contract.test_port"])

        def fake_worker(command, **kwargs):
            path = Path(command[-2])
            path.write_text(json.dumps({**record, field: value}))
            receipt = path.with_suffix(".receipt")
            receipt.write_text('{"duration_seconds":0.05}')
            return SimpleNamespace(returncode=0, receipt_path=receipt)

        for field, value in (("discovered", True), ("executed", True),
                             ("errors", False), ("skipped", False)):
            with self.subTest(field=field), \
                    patch.object(module_workers.process, "run", side_effect=fake_worker), \
                    self.assertRaises(ValueError):
                run_tool_tests.run_modules("freertos", [name], 1)

    def test_ci_only_domain_skip_cannot_reuse_a_previous_success(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            tests = root / "os/freertos"
            tests.mkdir(parents=True)
            (tests / "test_fixture.py").write_text(
                "import unittest\n"
                "class Domain(unittest.TestCase):\n"
                "    @unittest.skip('fixture')\n"
                "    def test_skipped(self): pass\n")
            runner = self.copy_cli(root)
            report = root / "execution.json"
            report.write_text('{"status": "passed"}\n')
            result = subprocess.run(
                [sys.executable, "-B", str(runner), "--suite", "freertos",
                 "--report", str(report)], capture_output=True, text=True,
                timeout=30, check=False)
            self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
            self.assertFalse(report.exists())

    def test_actual_execution_reports_nonzero_count(self):
        observed = []
        def first():
            observed.append("first")

        def second():
            observed.append("second")

        fixture = unittest.TestSuite([unittest.FunctionTestCase(first),
                                      unittest.FunctionTestCase(second)])
        record = self.run_fixture(fixture)
        self.assertEqual(observed, ["first", "second"])
        self.assertEqual(record["executed"], 2)
        self.assertEqual(record["discovered"], 2)
        self.assertEqual(record["status"], "passed")

    def test_equal_case_counts_do_not_hide_duplicate_or_unfinished_tests(self):
        class MissingSuccess(unittest.TestCase):
            def run(self, result=None):
                result.startTest(self)
                result.stopTest(self)

        class WrongIdentity(unittest.TestCase):
            def runTest(self):
                self.id = lambda: "substituted"

        first = unittest.FunctionTestCase(lambda: None)
        for cases in ([first, first], [MissingSuccess()], [WrongIdentity()]):
            with self.subTest(cases=cases), self.assertRaises(ValueError):
                self.run_fixture(unittest.TestSuite(cases))

    def test_directory_wall_time_includes_discovery_and_class_fixtures(self):
        class Fixture(unittest.TestCase):
            @classmethod
            def setUpClass(cls):
                time.sleep(0.02)

            @classmethod
            def tearDownClass(cls):
                time.sleep(0.02)

            def test_fast(self):
                pass

        def discovery(*args, **kwargs):
            time.sleep(0.02)
            return unittest.TestSuite([Fixture("test_fast")])

        with patch("unittest.TestLoader.discover", side_effect=discovery), \
                redirect_stderr(io.StringIO()):
            record = execute("testing")
        self.assertGreaterEqual(record["duration_seconds"], 0.06)
        self.assertEqual(record["executed"], 1)
        self.assertNotIn("module_durations_seconds", record)

    def test_slowest_cases_use_actual_result_durations_and_keep_only_ten(self):
        cases = []
        for index in range(12):
            def example():
                pass
            example.__name__ = f"case_{index}"
            cases.append(unittest.FunctionTestCase(example))
        times = [0, *[value for index in range(12) for value in (0, index + 1)], 20]
        with patch.object(run_tool_tests, "perf_counter", side_effect=times,
                          create=True):
            record = self.run_fixture(unittest.TestSuite(cases))
        self.assertEqual([item["duration_seconds"]
                          for item in record["slowest_tests"]],
                         list(range(12, 2, -1)))
        self.assertTrue(all(item["test"] for item in record["slowest_tests"]))
        self.assertEqual(record["duration_seconds"], 20)

    def test_class_setup_error_retains_empty_durations_and_actual_failure(self):
        class BrokenSetup(unittest.TestCase):
            @classmethod
            def setUpClass(cls):
                raise RuntimeError("actual class setup failed")

            def test_unreached(self):
                self.fail("class setup failed before this case")

        with self.assertRaises(ValueError) as caught:
            self.run_fixture(unittest.TestSuite([BrokenSetup("test_unreached")]))
        record = json.loads(str(caught.exception).split(": ", 1)[1])
        self.assertEqual(record["executed"], 0)
        self.assertEqual(record["errors"], 1)
        self.assertEqual(record["slowest_tests"], [])

    def assert_first_failure_stops_later_case(self, kind):
        with tempfile.TemporaryDirectory() as name:
            directory = Path(name)
            sentinel = directory / "later-case-ran"
            module = directory / ("test_failfast_" + directory.name + ".py")
            first = ("self.fail('first real failure')" if kind == "failure"
                     else "raise RuntimeError('first real error')")
            module.write_text(
                "from pathlib import Path\nimport unittest\n"
                "class ActualPlan(unittest.TestCase):\n"
                "    def test_00_first(self):\n"
                f"        {first}\n"
                "    def test_01_later(self):\n"
                f"        Path({str(sentinel)!r}).write_text('executed')\n")
            trace = io.StringIO()
            try:
                with redirect_stderr(trace), self.assertRaises(ValueError) as caught:
                    run_tool_tests.execute_directory(directory, "failure-fixture")
            finally:
                sys.modules.pop(module.stem, None)
                if str(directory) in sys.path:
                    sys.path.remove(str(directory))
            self.assertFalse(sentinel.exists())
            self.assertIn("first real " + kind, trace.getvalue())
            record = json.loads(str(caught.exception).split(": ", 1)[1])
            self.assertEqual(record["discovered"], 2)
            self.assertEqual(record["executed"], 1)
            self.assertEqual(record["failures"], int(kind == "failure"))
            self.assertEqual(record["errors"], int(kind == "error"))

    def test_first_actual_failure_keeps_trace_and_stops_later_case(self):
        self.assert_first_failure_stops_later_case("failure")

    def test_first_actual_error_keeps_trace_and_stops_later_case(self):
        self.assert_first_failure_stops_later_case("error")

    def test_empty_discovery_is_not_success(self):
        with self.assertRaises(ValueError):
            self.run_fixture(unittest.TestSuite())

    def test_skip_cannot_replace_actual_contract_execution(self):
        def skipped():
            raise unittest.SkipTest("Dependency is missing")

        tests = unittest.TestSuite([unittest.FunctionTestCase(lambda: None),
                                    unittest.FunctionTestCase(skipped)])
        with self.assertRaises(ValueError):
            self.run_fixture(tests)

    def test_failed_case_is_not_accepted(self):
        def failed():
            raise AssertionError("Required behavior is absent")

        with self.assertRaises(ValueError):
            self.run_fixture(unittest.TestSuite([unittest.FunctionTestCase(failed)]))

    def test_expected_failure_is_not_delivered_behavior(self):
        class ExpectedFailure(unittest.TestCase):
            @unittest.expectedFailure
            def runTest(self):
                self.fail("Required behavior is absent")

        with self.assertRaises(ValueError):
            self.run_fixture(unittest.TestSuite([ExpectedFailure()]))




HOST_GRAPH = "tools/testing/execution/test_host_dependencies.py"


class ChangedDomainTests(unittest.TestCase):
    def test_control_changes_execute_independent_clients_and_keep_header_checks(self):
        clients = "tools/testing/build/test_core_ports.py"
        for leaf in ("current", "motor", "modulation", "axis", "drive"):
            for path in (f"{leaf}/src/{leaf}.c", f"{leaf}/include/nexus/control/{leaf}.h",
                         f"{leaf}/CMakeLists.txt"):
                name = "components/control/" + path
                with self.subTest(file=name):
                    self.assertIn("testing", run_tool_tests.changed_suites([name]))
                    plan = run_tool_tests.commit_tool_plan([name])
                    self.assertIn(clients, plan.get("testing", ()))
                    if path.endswith(".h"):
                        self.assertIn("tools/testing/build/test_build_impact.py", plan["testing"])
                        self.assertIn("tools/configure/tests/resources/peripherals/"
                                      "test_resource_graph.py", plan["configure"])

    def test_integration_registry_and_shared_fixture_retain_complete_consumers(self):
        for path in ("tests/integration/__init__.py",
                     "tests/integration/resources/test_evidence_support.py"):
            with self.subTest(path=path):
                self.assertEqual(run_tool_tests.commit_tool_plan([path]),
                                 {"testing": None, "integration": None})

    def test_wheel_inputs_keep_installed_consumer_and_import_checks(self):
        for name in ("pyproject.toml", "tools/nexus_tooling/cli.py",
                     "tools/nexus_tooling/sdk.py", "tools/nexus_tooling/packaging/recipe.py",
                     "tools/nexus_tooling/vendor_source.py",
                     "tools/nexus_tooling/vendor_import_identity.py"):
            with self.subTest(path=name):
                plan = run_tool_tests.commit_tool_plan([name])
                modules = plan["testing"]
                if modules is not None:
                    self.assertIn("tools/testing/execution/test_installed_tooling.py", modules)
                    self.assertIn(HOST_GRAPH, modules)

    def test_vendor_tools_select_source_admission_configuration_and_sdk_checks(self):
        for filename in ("__init__.py", "vendor_source.py", "vendor_import_identity.py"):
            with self.subTest(filename=filename):
                name = "tools/nexus_tooling/" + filename
                plan = run_tool_tests.commit_tool_plan([name])
                for domain, module in (
                        ("ci", "scripts/ci/test_verify_vendor_source.py"),
                        ("ci", "scripts/ci/test_sdk_consumers.py"),
                        ("configure", "tools/configure/tests/resources/peripherals/test_generator_scope.py"),
                        ("testing", "tools/testing/sdk/test_sdk_import_set.py"),
                        ("testing", HOST_GRAPH)):
                    self.assertIn(domain, plan)
                    if plan[domain] is not None:
                        self.assertIn(module, plan[domain])

    def test_namespace_selection_requires_one_owned_nested_module(self):
        for groups, expected in (
                (("build",), ("tools/testing/build/test_fresh_tool.py", HOST_GRAPH)),
                (("build", "sdk"), None),
                (("build", "manual"), ("tools/testing/build/test_fresh_tool.py", HOST_GRAPH))):
            with self.subTest(groups=groups), tempfile.TemporaryDirectory() as name:
                root = Path(name)
                source = root / "tools/dev/fresh_tool.py"
                source.parent.mkdir(parents=True)
                source.write_text("# Owned tool fixture.\n")
                gate = root / HOST_GRAPH
                gate.parent.mkdir(parents=True)
                (gate.parent / "__init__.py").touch()
                gate.touch()
                for group in groups:
                    directory = root / "tools/testing" / group
                    directory.mkdir(parents=True)
                    if group != "manual":
                        (directory / "__init__.py").write_text("")
                    (directory / "test_fresh_tool.py").write_text("# Test module.\n")
                with patch.object(run_tool_tests, "ROOT", root):
                    self.assertEqual(run_tool_tests.commit_tool_plan([
                        "tools/dev/fresh_tool.py"]), {"testing": expected})

    def test_changed_nested_fixture_requires_owned_package_ancestors(self):
        name = ("tests/integration/providers/declarative_gd32f470/"
                "testing/test_supplier_admission.py")
        for packaged in (False, True):
            with self.subTest(packaged=packaged), tempfile.TemporaryDirectory() as name_root:
                root = Path(name_root)
                source = root / name
                source.parent.mkdir(parents=True)
                source.write_text("# Standalone supplier admission fixture.\n")
                if packaged:
                    directory = root / run_tool_tests.CI_SUITES["integration"]
                    for package in run_tool_tests.package_directories(directory, source):
                        (package / "__init__.py").write_text("")
                with patch.object(run_tool_tests, "ROOT", root):
                    expected = (name,) if packaged else None
                    self.assertEqual(run_tool_tests.commit_tool_plan([name]),
                                     {"integration": expected})

    def test_host_behavior_changes_keep_tools_in_their_separate_scope(self):
        for path in ("tests/behavior/core/future.c", "tests/behavior/io/future.h",
                     "tests/behavior/soc/private_model.h",
                     "tests/behavior/components/CMakeLists.txt"):
            with self.subTest(path=path):
                self.assertEqual(run_tool_tests.commit_tool_plan([path]), {})
        plan = run_tool_tests.commit_tool_plan([
            "tests/support/native/include/nexus/io/native/model.h"])
        self.assertTrue(plan.get("testing"))
        self.assertTrue(plan.get("configure"))

    def test_unreviewed_behavior_inputs_keep_their_tool_domains(self):
        for path, domains in (("tests/behavior/os/mpu_port_model.py", ("testing",)),
                              ("tests/behavior/future.json", ("testing", "configure")),
                              ("tests/behavior/future.unknown", run_tool_tests.SUITES)):
            with self.subTest(path=path):
                self.assertEqual(run_tool_tests.commit_tool_plan([path]), dict.fromkeys(domains))

    def test_multiple_tool_edits_discover_each_domain_once_per_plan(self):
        names = ["scripts/ci/verification.py", "scripts/ci/verification_impact.py"]
        with patch.object(run_tool_tests, "discover_modules",
                          wraps=run_tool_tests.discover_modules) as discover:
            for attempt in (1, 2):
                plan = run_tool_tests.commit_tool_plan(names)
                self.assertEqual(plan["ci"], ("scripts/ci/test_verification.py",
                                              "scripts/ci/test_verification_impact.py"))
                self.assertEqual(discover.call_count, attempt)

    def test_linked_gd32_verifier_keeps_host_and_assembly_contracts(self):
        folder = "tests/integration/assemblies/gd32_freertos_gpio/"
        module = folder + "test_selection.py"
        self.assertIn(module, run_tool_tests.discover_modules("integration"))
        self.assertEqual(run_tool_tests.commit_tool_plan([folder + "verify.py"]),
                         {"testing": None, "integration": (module,)})

    def test_google_plan_helper_selects_its_complete_behavior_contract(self):
        self.assertEqual(run_tool_tests.commit_tool_plan([
            "tests/cmake/GooglePlan.cmake"]), {"testing": (
                "tools/testing/build/test_google_plan.py",)})

    def test_support_changes_select_the_complete_evidence_reader_contracts(self):
        self.assertEqual(run_tool_tests.commit_tool_plan([
            "tools/maintenance/capabilities.py"]), {"testing": (
                HOST_GRAPH, "tools/testing/execution/test_maintenance.py",
                "tools/testing/execution/test_support_selection.py")})

    def test_maintained_aliases_reference_existing_sources_and_complete_modules(self):
        for source, modules in run_tool_tests.COMMIT_ALIASES.items():
            with self.subTest(source=source):
                self.assertTrue((ROOT / source).is_file(), source)
                self.assertTrue(modules, source)
                for module in modules:
                    self.assertIsNotNone(run_tool_tests.module_domain(module), module)
                    self.assertTrue((ROOT / module).is_file(), module)

    def test_commit_message_checker_selects_its_complete_test_module(self):
        self.assertEqual(run_tool_tests.commit_tool_plan([
            "scripts/ci/check_commit_message.py",
            "scripts/ci/test_commit_message.py"]),
            {"ci": ("scripts/ci/test_commit_message.py",), "testing": (HOST_GRAPH,)})

    def test_coupled_assembly_selects_complete_ownership_and_ir_modules(self):
        plan = run_tool_tests.commit_tool_plan([
            "tools/configure/coupled_assembly.py"])
        self.assertIsNotNone(plan.get("configure"))
        self.assertTrue({
            "tools/configure/tests/resources/clocks/test_power_stage_domains.py",
            "tools/configure/tests/resources/peripherals/test_controller_integration.py",
            "tools/configure/tests/ir/test_static_ir.py",
            "tools/configure/tests/resources/peripherals/test_platform_lifecycle.py",
            "tools/configure/tests/emission/test_factory_features.py",
            "tools/configure/tests/emission/test_runtime.py",
        }.issubset(plan["configure"]))

    def test_build_provenance_retains_the_standalone_ctest_fixture(self):
        plan = run_tool_tests.commit_tool_plan(["tools/dev/provenance.py"])
        self.assertIsNone(plan["testing"])
        self.assertIn("scripts/ci/test_platform_ci.py", plan.get("ci", ()))

    def test_preset_helper_selects_its_consumer_and_build_contracts(self):
        self.assertEqual(run_tool_tests.commit_tool_plan([
            "tools/dev/presets.py"]), {"testing": (
                "tools/testing/build/test_build_workflow.py", HOST_GRAPH,
                "tools/testing/execution/test_tdd_gate.py",
                "tools/testing/sdk/test_sdk_verification_call.py")})

    def test_commit_plan_selects_modules_for_build_and_policy_changes(self):
        plan = run_tool_tests.commit_tool_plan([
            "AGENTS.md", ".pre-commit-config.yaml", ".gersemirc",
            "dependencies/environment.lock.json",
            "dependencies/python-tools-linux-cp312.lock.json",
            "cmake/platform/SDK.cmake", "tools/dev/timings.py",
            "tools/testing/execution/test_dev_timings.py"])
        self.assertTrue(plan)
        self.assertTrue(all(files for files in plan.values()))
        self.assertIn("tools/testing/execution/test_tool_runner.py", plan["testing"])
        self.assertIn("tools/testing/execution/test_dev_timings.py", plan["testing"])
        self.assertIn("tools/testing/build/test_cmake_helpers.py", plan["testing"])
        self.assertIn("scripts/ci/test_install_dev_tools.py", plan["ci"])
        self.assertLess(sum(map(len, plan.values())), 20)

    def test_commit_facts_use_selected_assemblies_and_resource_contracts(self):
        plan = run_tool_tests.commit_tool_plan([
            "io/include/nexus/io/gpio.h", "soc/stm32/stm32f4/facts/devices.json",
            "boards/stm32f407zg_qiming_v41/board.json"])
        self.assertEqual(plan["testing"], ("tools/testing/build/test_build_impact.py",))
        self.assertIn("tools/configure/tests/resources/peripherals/test_resource_graph.py", plan["configure"])

    def test_commit_unknown_and_vendor_lock_changes_keep_full_domains(self):
        for name in ("future/build-policy.bin", "tools/future_policy.py",
                     "future/custom.cmake", "future/dev.py", "cmake/future-policy.cmake",
                     "integrations/missing.cmake",
                     "vendors/library/CMakeLists.txt",
                     ".github/workflows/future-input.dat",
                     "dependencies/stm32f4-hal.lock.json"):
            with self.subTest(path=name):
                plan = run_tool_tests.commit_tool_plan([name])
                self.assertTrue(plan)
                self.assertTrue(all(files is None for files in plan.values()))

    def test_stale_cross_domain_alias_keeps_its_declared_full_domain(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            source = root / "tools/measurement/resources.py"
            source.parent.mkdir(parents=True)
            source.write_text("# Resource parser fixture.\n")
            for deleted_source in (False, True):
                with self.subTest(deleted_source=deleted_source):
                    if deleted_source:
                        source.unlink()
                    with patch.object(run_tool_tests, "ROOT", root):
                        self.assertEqual(run_tool_tests.commit_tool_plan([
                            "tools/measurement/resources.py"]),
                            {"testing": None, "integration": None})

    def test_unknown_namespace_does_not_borrow_another_tools_named_test(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            source = root / "tools/future/dev.py"
            source.parent.mkdir(parents=True)
            source.write_text("# Unreviewed tool namespace.\n")
            tests = root / "tools/testing"
            tests.mkdir(parents=True)
            (tests / "test_dev.py").write_text("# Covers tools/dev/dev.py.\n")
            with patch.object(run_tool_tests, "ROOT", root):
                self.assertEqual(run_tool_tests.commit_tool_plan([
                    "tools/future/dev.py"]), {"testing": None})

    def test_unknown_existing_test_json_keeps_full_domain(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            source = root / "tests/future.json"
            source.parent.mkdir(parents=True)
            source.write_text("{}\n")
            for name in run_tool_tests.FACT_TESTS:
                module = root / name
                module.parent.mkdir(parents=True, exist_ok=True)
                module.write_text("# Maintained module fixture.\n")
            with patch.object(run_tool_tests, "ROOT", root):
                self.assertEqual(run_tool_tests.commit_tool_plan([
                    "tests/future.json"]), {"testing": None, "configure": None})

    def test_external_provider_descriptor_uses_its_package_contract(self):
        plan = run_tool_tests.commit_tool_plan([
            "tests/integration/providers/external_provider/provider/nexus-soc.json"])
        self.assertEqual(plan, {"configure": (
            "tools/configure/tests/schema/test_external_package.py",)})

    def test_board_wiring_selects_its_declared_electrical_contract(self):
        contract = "tools/configure/tests/resources/pins/test_qiming_board_facts.py"
        for board in ("stm32f407zg_qiming_core", "stm32f407zg_qiming_v41",
                      "stm32f407ve_sky_qingchun"):
            with self.subTest(board=board):
                plan = run_tool_tests.commit_tool_plan([f"boards/{board}/board.json"])
                self.assertEqual(plan["testing"], ("tools/testing/build/test_build_impact.py",))
                self.assertEqual(contract in plan["configure"], "qiming" in board)
                self.assertNotIn(None, plan.values())

    def test_build_helpers_run_their_actual_firmware_and_workflow_contracts(self):
        budgets = {"tests/integration/resources/test_image_manifest.py",
                   "tests/integration/sdk/test_build_system.py",
                   "tests/integration/sdk/test_runtime_sdk.py",
                   "tests/integration/resources/test_build_artifacts.py",
                   "tests/integration/resources/test_measurement_resources.py"}
        cases = {
            "tools/measurement/resources.py": ("integration", budgets),
            "tools/measurement/build_resources.py": ("integration", budgets),
            "tools/measurement/elf.py": ("integration", budgets | {
                "tests/integration/resources/test_image_artifacts.py"}),
            "scripts/ci/reference_matrix.py": ("ci", {
                "scripts/ci/test_platform_ci.py"}),
            "tools/testing/arm_links.py": ("testing", {
                "tools/testing/execution/test_affected_arm_links.py", "tools/testing/execution/test_tdd_gate.py"}),
        }
        for path, (domain, modules) in cases.items():
            with self.subTest(path=path):
                expected = {domain: tuple(sorted(modules))}
                testing = {*expected.get("testing", ()), HOST_GRAPH}
                if path.startswith("tools/measurement/"):
                    testing.add("tools/testing/execution/test_installed_tooling.py")
                expected["testing"] = tuple(sorted(testing))
                self.assertEqual(run_tool_tests.commit_tool_plan([path]), expected)

    def test_actual_image_and_abi_changes_retain_per_consumer_checks(self):
        for name in ("tools/measurement/build_profile.py", "tools/measurement/artifacts.py",
                     "cmake/platform/BuildProfile.cmake", "cmake/platform/Firmware.cmake",
                     "cmake/platform/FinalizeFirmware.cmake", "cmake/platform/RecheckFirmware.cmake",
                     "cmake/Nexus.cmake", "cmake/platform/Configure.cmake",
                     "tools/evidence/identity.py", "tools/evidence/common.py",
                     "tools/dev/process.py", "tools/dev/provenance.py",
                     "os/freertos/CMakeLists.txt"):
            with self.subTest(path=name):
                plan = run_tool_tests.commit_tool_plan([name])
                expected = {"tests/integration/resources/test_image_manifest.py",
                            "tests/integration/resources/test_build_artifacts.py",
                            "tests/integration/resources/test_measurement_resources.py",
                            "tests/integration/sdk/test_build_system.py",
                            "tests/integration/sdk/test_runtime_sdk.py"}
                self.assertIn("integration", plan)
                if plan["integration"] is not None:
                    self.assertTrue(expected <= set(plan["integration"]), plan)
                self.assertIn("testing", plan)
                if plan["testing"] is not None:
                    self.assertIn("tools/testing/execution/test_installed_tooling.py",
                                  plan["testing"])

    def test_runtime_target_changes_rebuild_external_consumers(self):
        for name in ("core/CMakeLists.txt", "os/CMakeLists.txt", "io/CMakeLists.txt",
                     "integrations/Power.cmake", "components/algorithms/CMakeLists.txt",
                     "components/services/health/CMakeLists.txt",
                     "components/devices/lsm6dsox/CMakeLists.txt"):
            with self.subTest(path=name):
                plan = run_tool_tests.commit_tool_plan([name])
                self.assertTrue(all(plan.values()), plan)
                selected = {module for modules in plan.values() for module in modules}
                self.assertTrue({"tools/testing/build/test_core_ports.py",
                                 "tools/testing/build/test_component_ports.py",
                                 "tools/testing/build/test_ip_engines.py",
                                 "tools/testing/build/test_runtime_boundaries.py",
                                 "tools/testing/execution/test_timebase_bridge.py"} <= selected,
                                plan)

    def test_native_launcher_changes_keep_cmake_and_target_policy_tests(self):
        for name in ("tests/CMakeLists.txt", "cmake/platform/Options.cmake"):
            with self.subTest(path=name):
                plan = run_tool_tests.commit_tool_plan([name])
                selected = {module for modules in plan.values() for module in modules}
                self.assertTrue(set(run_tool_tests.CMAKE_TESTS) <= selected, plan)
                self.assertIn("tools/testing/build/test_target_policy_boundaries.py",
                              selected)

    def test_assembly_and_workflow_edits_retain_all_worker_contracts(self):
        required = {"scripts/ci/test_platform_ci.py",
                    "scripts/ci/test_declared_io_assemblies.py",
                    "scripts/ci/test_assembly_chunks.py"}
        for name in ("scripts/ci/assembly_chunks.py",
                     ".github/workflows/build-matrix.yml"):
            with self.subTest(path=name):
                plan = run_tool_tests.commit_tool_plan([name])
                self.assertTrue(required <= set(plan["ci"] or ()), plan)

    def test_sdk_device_fixture_avoids_unrelated_global_checks(self):
        plan = run_tool_tests.commit_tool_plan([
            "cmake/package/verification/device_tmp117/f407.toml",
            "components/devices/tmp117/src/i2c_transport.c"])
        self.assertEqual(plan, {"testing": ("tools/testing/sdk/test_sdk_device_image_policy.py",)})

    def test_sdk_code_and_known_fixture_inputs_select_both_complete_domains(self):
        for name in ("cmake/package/package_source_sdk.py",
                     "cmake/package/verify_consumers.py",
                     "cmake/package/verification/example/main.c",
                     "cmake/package/verification/example/public.h",
                     "cmake/package/verification/example/assembly.toml",
                     "cmake/package/verification/example/board.json"):
            with self.subTest(path=name):
                self.assertEqual(run_tool_tests.changed_suites([name]),
                                 ("testing", "configure"))

    def test_sdk_fixture_build_rules_and_unknown_inputs_keep_all_domains(self):
        for name in ("cmake/package/verification/example/CMakeLists.txt",
                     "cmake/package/verification/example/custom.cmake",
                     "cmake/package/verification/example/helper.py",
                     "cmake/package/verification/example/data.unknown",
                     "cmake/package/future-policy.py",
                     "cmake/platform/Firmware.cmake",
                     "cmake/toolchains/arm-gcc.cmake",
                     "cmake/presets/native.json",
                     "tests/cmake/GoogleTest.cmake",
                     "tools/testing/run_tool_tests.py",
                     "tools/dev/change_paths.py",
                     "scripts/ci/tdd_gate.py"):
            with self.subTest(path=name):
                self.assertEqual(run_tool_tests.changed_suites([name]),
                                 tuple(run_tool_tests.SUITES))

    def test_deleted_and_renamed_fixture_paths_retain_their_domain_union(self):
        self.assertEqual(run_tool_tests.changed_suites([
            "cmake/package/verification/removed/consumer.c",
            "cmake/package/verification/new/consumer.c"]),
            ("testing", "configure"))
        self.assertEqual(run_tool_tests.changed_suites([
            "cmake/package/verification/old/consumer.c",
            "future-location/consumer.c"]), tuple(run_tool_tests.SUITES))
        self.assertEqual(run_tool_tests.changed_suites([
            "cmake/package/verify_consumers.py", ".github/workflows/build.yml"]),
            tuple(run_tool_tests.SUITES))

    def test_documentation_does_not_select_behavioral_tool_domains(self):
        self.assertEqual(run_tool_tests.changed_suites([
            ".github/workflows/README.md", "tools/configure/README.md",
            "cmake/package/README.md"]), ())

    def test_workflow_readme_does_not_expand_a_production_change(self):
        self.assertEqual(run_tool_tests.changed_suites([
            ".github/workflows/README.md", "core/src/time.c"]),
            ())

    def test_firmware_sources_do_not_select_tool_domains(self):
        for name in ("core/src/time.c", "arch/arm/cortex_m/interrupt.S",
                     "platform/clock_domain/src/clock_domain.c", "drivers/ip/bxcan/can.c",
                     "os/freertos/mutex.c", "io/src/gpio.c",
                     "soc/stm32/stm32f4/drivers/uart/uart_hal.c",
                     "boards/stm32f407zg-qiming-v41/board.c",
                     "components/services/storage/storage.c",
                     "tests/integration/test_gpio.cpp"):
            with self.subTest(path=name):
                self.assertEqual(run_tool_tests.changed_suites([name]), ())

    def test_headers_and_package_data_keep_configuration_boundaries(self):
        for name in ("core/include/nexus/core/result.h",
                     "io/include/nexus/io/gpio.h",
                     "soc/stm32/stm32f4/drivers/uart/binding.json",
                     "boards/stm32f407zg-qiming-v41/board.json",
                     "tests/integration/uart/assembly.toml"):
            with self.subTest(path=name):
                self.assertEqual(run_tool_tests.changed_suites([name]),
                                 ("testing", "configure"))

    def test_unknown_firmware_and_external_inputs_keep_all_domains(self):
        for name in ("soc/stm32/stm32f4/future-policy.py",
                     "core/new-build-input.dat", "new-provider/driver.c"):
            with self.subTest(path=name):
                self.assertEqual(run_tool_tests.changed_suites([name]),
                                 tuple(run_tool_tests.SUITES))

    def test_tool_changes_and_mixed_paths_keep_the_affected_domain_union(self):
        self.assertEqual(run_tool_tests.changed_suites([
            "core/src/time.c", "tools/dev/presets.py"]), ("testing",))
        self.assertEqual(run_tool_tests.changed_suites([
            "io/src/gpio.c", "tools/configure/generation/bindings.py"]),
            ("testing", "configure"))

    def test_complete_domains_follow_actual_changes_and_deletions(self):
        self.assertEqual(run_tool_tests.changed_suites(["soc/stm32/driver.c"]),
                         ())
        self.assertEqual(run_tool_tests.changed_suites([
            "tools/configure/removed.py", "README.md"]),
            ("testing", "configure"))
        self.assertEqual(run_tool_tests.changed_suites(["scripts/validation/junit.py"]),
                         tuple(run_tool_tests.SUITES))
        self.assertEqual(run_tool_tests.changed_suites(["new-build-entry.py"]),
                         tuple(run_tool_tests.SUITES))

    def test_maintenance_policy_is_a_behavioral_input(self):
        from tools.dev.change_paths import behavioral
        self.assertTrue(behavioral("AGENTS.md"))


if __name__ == "__main__":
    unittest.main()
