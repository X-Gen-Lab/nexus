"""Exercise single-pass CI execution and complete case-level admission."""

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

from scripts.ci import native_contracts


class NativeExecutionTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(
            prefix="nexus CI contracts ")
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.build = self.root / "build" / "native-debug"
        self.build.mkdir(parents=True)
        self.output = self.build / "tdd"
        self.output.mkdir()
        self.summary = self.output / "execution.json"
        self.summary.write_text('{"stale": true}\n')
        self.binaries = []
        cmake = ["cmake_minimum_required(VERSION 3.31)",
                 "project(execution NONE)", "enable_testing()"]
        for name in ("first", "second"):
            binary = self.build / name
            binary.write_text(
                f"#!{sys.executable}\n"
                "import os, pathlib, sys\n"
                "if '--gtest_list_tests' in sys.argv:\n"
                "    print('Contract.\\n  Normal\\n  DISABLED_Explicit')\n"
                "    raise SystemExit(0)\n"
                "root = pathlib.Path(__file__).parent\n"
                "name = pathlib.Path(__file__).name\n"
                "count = root / (name + '.count')\n"
                "count.write_text(str(int(count.read_text()) + 1) "
                "if count.exists() else '1')\n"
                "for key in ('GTEST_FILTER', 'GTEST_TOTAL_SHARDS', "
                "'GTEST_SHARD_INDEX'):\n"
                "    assert key not in os.environ\n"
                "assert os.environ['GTEST_ALSO_RUN_DISABLED_TESTS'] == '1'\n"
                "assert os.environ['GTEST_REPEAT'] == '1'\n"
                "output = pathlib.Path(os.environ['GTEST_OUTPUT'][4:])\n"
                "output.mkdir(parents=True, exist_ok=True)\n"
                "mode = (root / 'mode').read_text() "
                "if (root / 'mode').exists() else ''\n"
                "cases = ['Normal', 'DISABLED_Explicit']\n"
                "if mode == 'partial': cases.pop()\n"
                "if mode == 'wrong': cases[1] = 'Other'\n"
                "if mode == 'duplicate': cases[1] = 'Normal'\n"
                "if mode == 'extra': cases.append('Other')\n"
                "if mode == 'empty': cases.clear()\n"
                "xml = '<testsuites name=\"AllTests\" tests=\"' "
                "+ str(len(cases)) + '\"><testsuite name=\"Contract\">'\n"
                "xml += ''.join('<testcase classname=\"Contract\" name=\"' "
                "+ case + '\" status=\"run\" result=\"completed\"/>' "
                "for case in cases)\n"
                "xml += '</testsuite></testsuites>'\n"
                "if mode != 'missing': "
                "(output / (name + '.xml')).write_text(xml)\n"
                "if mode == 'extra-report': "
                "(output / 'unplanned.xml').write_text(xml)\n"
            )
            binary.chmod(0o755)
            self.binaries.append(binary)
            cmake.append(f'add_test(NAME {name} COMMAND "{binary}")')
        self.ordinary = self.build / "ordinary"
        self.ordinary.write_text(
            f"#!{sys.executable}\nraise SystemExit(0)\n")
        self.ordinary.chmod(0o755)
        cmake.append(f'add_test(NAME ordinary COMMAND "{self.ordinary}")')
        self.cmake = cmake
        self.configure()
        (self.root / "CMakePresets.json").write_text(json.dumps({
            "version": 6,
            "configurePresets": [{
                "name": "native-debug", "generator": "Unix Makefiles",
                "binaryDir": "${sourceDir}/build/native-debug",
            }],
            "testPresets": [{
                "name": "native-debug", "configurePreset": "native-debug",
                "execution": {"noTestsAction": "error"},
            }],
        }))
        (self.build / "google-contracts.json").write_text(json.dumps({
            "schema": 1, "executables": list(map(str, self.binaries)),
        }))

    def configure(self):
        (self.root / "CMakeLists.txt").write_text("\n".join(self.cmake) + "\n")
        cmake = shutil.which("cmake")
        self.assertIsNotNone(cmake)
        result = subprocess.run([cmake, "-S", str(self.root), "-B",
                                 str(self.build)], capture_output=True,
                                text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def execute(self, preset="native-debug", *options):
        output = io.StringIO()
        with patch.object(native_contracts, "ROOT", self.root), \
                redirect_stdout(output), redirect_stderr(output):
            result = native_contracts.main(["--preset", preset, *options])
        return result, output.getvalue()

    def assert_rejected(self):
        result, output = self.execute()
        self.assertEqual(result, 1, output)
        self.assertFalse(self.summary.exists(), output)

    def test_required_build_schedule_rejects_missing_plan_before_ctest(self):
        args = type("Options", (), dict(preset="native-debug",
                                        observe_only=False,
                                        require_build_schedule=True))
        with patch.object(native_contracts, "ROOT", self.root), \
                redirect_stdout(io.StringIO()), \
                self.assertRaisesRegex(ValueError, "build schedule"):
            native_contracts.execute_native(args, self.build)
        self.assertFalse(self.summary.exists())
        self.assertFalse(any(p.with_suffix(".count").exists()
                             for p in self.binaries))

    def test_all_ctest_and_google_cases_execute_once_with_clean_settings(self):
        with patch.dict(os.environ, {"GTEST_FILTER": "Missing*",
                                     "GTEST_TOTAL_SHARDS": "2",
                                     "GTEST_SHARD_INDEX": "1"}):
            result, output = self.execute()
        self.assertEqual(result, 0, output)
        record = json.loads(self.summary.read_text())
        self.assertEqual(record["passed"], 4)
        self.assertEqual(record["ctest"]["passed"], 3)
        for binary in self.binaries:
            self.assertEqual(binary.with_suffix(".count").read_text(), "1")

    def test_matrix_binds_build_and_writes_only_fresh_runtime_reports(self):
        output = self.root / "artifacts"
        previous = self.summary.read_bytes()
        result, _ = self.execute("native-debug", "--matrix-run",
                                 str(self.root / "other"), str(output))
        self.assertEqual(result, 1)
        self.assertFalse(output.exists())
        options = ("--matrix-run", str(self.build), str(output))
        result, text = self.execute("native-debug", *options)
        self.assertEqual(result, 0, text)
        self.assertEqual(json.loads((output / "execution.json").read_bytes())["passed"], 4)
        self.assertTrue((output / "ctest-results.xml").is_file())
        self.assertEqual(len(list((output / "google").glob("*.xml"))), 2)
        self.assertEqual(self.summary.read_bytes(), previous)
        self.assertFalse((self.build / "ctest-results.xml").exists())
        self.assertEqual(self.execute("native-debug", *options)[0], 1)
        for binary in self.binaries:
            self.assertEqual(binary.with_suffix(".count").read_text(), "1")

    def test_thread_sanitizer_profile_uses_the_complete_unfiltered_plan(self):
        path = self.root / "CMakePresets.json"
        presets = json.loads(path.read_text())
        for kind in ("configurePresets", "testPresets"):
            presets[kind][0]["name"] = "native-tsan"
        presets["testPresets"][0]["configurePreset"] = "native-tsan"
        path.write_text(json.dumps(presets))
        result, output = self.execute("native-tsan")
        self.assertEqual(result, 0, output)
        record = json.loads(self.summary.read_text())
        self.assertEqual(record["preset"], "native-tsan")
        self.assertEqual(record["ctest"]["passed"], 3)
        self.assertEqual(record["passed"], 4)

    def test_partial_google_run_rejects_even_if_ctest_succeeds(self):
        (self.build / "mode").write_text("partial")
        self.assert_rejected()

    def test_equal_count_with_different_case_identity_rejects(self):
        (self.build / "mode").write_text("wrong")
        self.assert_rejected()

    def test_duplicate_case_identity_rejects(self):
        (self.build / "mode").write_text("duplicate")
        self.assert_rejected()

    def test_extra_case_rejects(self):
        (self.build / "mode").write_text("extra")
        self.assert_rejected()

    def test_empty_google_run_rejects(self):
        (self.build / "mode").write_text("empty")
        self.assert_rejected()

    def test_unplanned_google_report_rejects(self):
        (self.build / "mode").write_text("extra-report")
        self.assert_rejected()

    def test_missing_google_xml_cannot_reuse_previous_success(self):
        old = self.output / "google" / "first.xml"
        old.parent.mkdir()
        old.write_text('<testsuites name="AllTests"/>')
        os.utime(old, (1, 1))
        (self.build / "mode").write_text("missing")
        self.assert_rejected()
        self.assertFalse(old.exists())

    def test_failed_ordinary_ctest_rejects_google_success(self):
        self.ordinary.write_text(
            self.ordinary.read_text().replace("SystemExit(0)", "SystemExit(1)"))
        self.assert_rejected()

    def test_mixed_skipped_ctest_cannot_establish_complete_execution(self):
        self.ordinary.write_text(
            self.ordinary.read_text().replace("SystemExit(0)", "SystemExit(7)"))
        self.cmake.append("set_tests_properties(ordinary PROPERTIES "
                          "SKIP_RETURN_CODE 7)")
        self.configure()
        self.assert_rejected()

    def test_unregistered_google_binary_rejects_before_execution(self):
        self.cmake = [line for line in self.cmake
                      if not line.startswith("add_test(NAME second ")]
        self.configure()
        self.assert_rejected()
        for binary in self.binaries:
            self.assertFalse(binary.with_suffix(".count").exists())

    def test_duplicate_executable_manifest_rejects(self):
        (self.build / "google-contracts.json").write_text(json.dumps({
            "schema": 1,
            "executables": [str(self.binaries[0]), str(self.binaries[0])],
        }))
        self.assert_rejected()

    def test_extra_filtered_registration_cannot_repeat_a_google_binary(self):
        self.cmake.append(
            f'add_test(NAME again COMMAND "{self.binaries[0]}" '
            '--gtest_filter=*)')
        self.configure()
        self.assert_rejected()
        for binary in self.binaries:
            self.assertFalse(binary.with_suffix(".count").exists())

    def test_preset_filter_cannot_hide_an_ordinary_contract(self):
        path = self.root / "CMakePresets.json"
        presets = json.loads(path.read_text())
        presets["testPresets"][0]["filter"] = {
            "exclude": {"name": "ordinary"},
        }
        path.write_text(json.dumps(presets))
        self.assert_rejected()

    def test_ctest_preset_cannot_redirect_execution_outside_the_locked_build(self):
        other = self.root / "build/other"
        other.mkdir()
        marker = other / "loaded"
        (other / "CTestTestfile.cmake").write_text(
            f'file(WRITE "{marker.as_posix()}" "wrong build")\n' +
            (self.build / "CTestTestfile.cmake").read_text())
        path = self.root / "CMakePresets.json"
        presets = json.loads(path.read_text())
        presets["configurePresets"].append({
            "name": "other", "generator": "Unix Makefiles", "binaryDir": str(other),
        })
        presets["testPresets"][0]["configurePreset"] = "other"
        path.write_text(json.dumps(presets))
        result, output = self.execute()
        self.assertFalse(marker.exists(), output)
        self.assertEqual(result, 0, output)

    def test_mode_independent_python_tool_cannot_enter_native_runtime_plan(self):
        self.cmake[-1] = (
            f'add_test(NAME ordinary COMMAND "{sys.executable}" '
            '-c "raise SystemExit(0)")')
        self.configure()
        self.assert_rejected()
        for binary in self.binaries:
            self.assertFalse(binary.with_suffix(".count").exists())

    def test_aliased_ordinary_runtime_command_rejects_before_discovery(self):
        alias = self.build / "ordinary-alias"
        alias.symlink_to(self.ordinary)
        self.cmake[-1] = f'add_test(NAME ordinary COMMAND "{alias}")'
        self.configure()
        self.assert_rejected()
        for binary in self.binaries:
            self.assertFalse(binary.with_suffix(".count").exists())

    def test_runtime_scenario_arguments_preserve_the_complete_plan(self):
        self.cmake[-1] = (
            f'add_test(NAME ordinary COMMAND "{self.ordinary}" scenario)')
        self.configure()
        result, output = self.execute()
        self.assertEqual(result, 0, output)
        record = json.loads(self.summary.read_text())
        self.assertEqual(record["ctest"]["passed"], 3)
        self.assertEqual(record["passed"], 4)



class NativeBuildTests(unittest.TestCase):
    """Actual default edges, including distinct compiles of one model and a shared prerequisite."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="native graph ")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.build = self.root / "build/native-debug"
        (self.root / "CMakePresets.json").write_text(json.dumps({
            "version": 6,
            "configurePresets": [{"name": "native-debug", "generator": "Ninja",
                                  "binaryDir": "${sourceDir}/build/native-debug",
                                  "cacheVariables": {"CMAKE_EXPORT_COMPILE_COMMANDS": "ON"}}],
            "buildPresets": [{"name": "native-debug", "configurePreset": "native-debug"}],
        }))
        (self.root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.31)\nproject(groups C)\n"
            "add_library(shared STATIC shared.c)\n"
            "add_library(unselected STATIC EXCLUDE_FROM_ALL shared.c)\n"
            "add_executable(alpha model.c)\nadd_executable(beta model.c)\n"
            "target_link_libraries(alpha PRIVATE shared)\n"
            "target_link_libraries(beta PRIVATE shared)\n"
            "target_compile_definitions(alpha PRIVATE MODE=1)\n"
            "target_compile_definitions(beta PRIVATE MODE=2)\n")
        (self.root / "shared.c").write_text("int increment(int x) { return x + 1; }\n")
        (self.root / "model.c").write_text(
            "int increment(int);\nint main(void) { return increment(MODE); }\n")
        subprocess.run(["cmake", "--preset", "native-debug"], cwd=self.root, check=True,
                       capture_output=True)
        self.schedule = self.build / "tdd/build-schedule.json"

    def run_build(self):
        from scripts.ci import native_build
        from tools.dev import dev
        with patch.object(dev, "ROOT", self.root), \
                patch.object(native_contracts, "ROOT", self.root), \
                redirect_stdout(io.StringIO()):
            return native_build.main(["--preset", "native-debug", "--parallel", "2", "--shards", "2"])

    def test_disjoint_default_subgraphs_keep_shared_object_and_real_contexts(self):
        self.assertEqual(self.run_build(), 0)
        from scripts.ci import scheduling
        record = json.loads(self.schedule.read_text())
        scheduling.validate_schedule(record)
        self.assertEqual(len(record["contexts"]), 3)
        self.assertEqual(len(record["excluded"]), 1)
        self.assertEqual(len(record["results"]), 2)
        self.assertEqual(len(record["shards"]), 2)
        self.assertEqual(len(set(record["completed"])), 2)
        targets = record["targets"]
        shared = set(targets[0]["inputs"]) & set(targets[1]["inputs"])
        self.assertTrue(any("shared.c." in output for output in shared))
        self.assertEqual(sum(len(row["outputs"]) for row in record["results"]), 5)
        self.assertTrue(record["results"][-1]["outputs"])
        receipt = Path(record["results"][-1]["receipt"]["path"])
        self.assertNotIn("--target", json.loads(receipt.read_text())["command"])

    def test_custom_outputs_are_not_restarted_by_the_default_build(self):
        with (self.root / "CMakeLists.txt").open("a") as stream:
            stream.write(
                "add_custom_command(OUTPUT extra.c\n"
                "  COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/extra.c extra.c\n"
                "  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/extra.c)\n"
                "target_sources(alpha PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/extra.c)\n")
        (self.root / "extra.c").write_text("int extra(void) { return 2; }\n")
        subprocess.run(["cmake", "--preset", "native-debug"], cwd=self.root, check=True,
                       capture_output=True)
        self.assertEqual(self.run_build(), 0)
        record = json.loads(self.schedule.read_text())
        alpha, = record["shards"][-1]["members"]
        self.assertEqual(Path(alpha).stem, "alpha")
        self.assertIn(alpha, record["results"][-1]["outputs"])

    def test_outputs_cannot_be_attributed_to_an_unrelated_shard(self):
        self.assertEqual(self.run_build(), 0)
        from scripts.ci import scheduling
        record = json.loads(self.schedule.read_text())
        left, right = record["results"][:2]
        left["outputs"], right["outputs"] = right["outputs"], left["outputs"]
        with self.assertRaisesRegex(ValueError, "shard"):
            scheduling.validate_schedule(record)

    def test_trial_compilation_cannot_reuse_another_preset_or_stale_receipt(self):
        self.assertEqual(self.run_build(), 0)
        from tools.dev import dev
        with patch.object(dev, "ROOT", self.root):
            # The real default graph exceeds 4 MiB after the per-shard receipts.
            with self.schedule.open("ab") as stream:
                stream.write(b" " * (4 << 20))
            native_contracts.verify_schedule("native-debug", self.build)
            with self.assertRaisesRegex(ValueError, "schedule"):
                native_contracts.verify_schedule("native-asan", self.build)
            result = json.loads(self.schedule.read_text())["results"][0]
            receipt = Path(result["receipt"]["path"])
            receipt.write_text(receipt.read_text() + "\n")
            with self.assertRaisesRegex(ValueError, "receipt"):
                native_contracts.verify_schedule("native-debug", self.build)

    def test_an_extra_compile_after_the_build_invalidates_the_schedule(self):
        self.assertEqual(self.run_build(), 0)
        from tools.dev import dev
        log = self.build / ".ninja_log"
        line = next(row for row in log.read_text().splitlines()
                    if "shared.c." in row)
        with log.open("a") as stream:
            stream.write(line + "\n")
        with patch.object(dev, "ROOT", self.root), self.assertRaisesRegex(ValueError, "Ninja"):
            native_contracts.verify_schedule("native-debug", self.build)

    def test_unsuccessful_link_cannot_reuse_a_prior_schedule(self):
        self.schedule.parent.mkdir()
        self.schedule.write_text('{"status":"passed"}')
        (self.root / "shared.c").write_text("int unrelated(void) { return 1; }\n")
        with redirect_stderr(io.StringIO()):
            self.assertNotEqual(self.run_build(), 0)
        self.assertNotEqual(json.loads(self.schedule.read_text())["status"], "passed")


if __name__ == "__main__":
    unittest.main()
