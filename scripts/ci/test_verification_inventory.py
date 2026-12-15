"""Check identities independently of successful execution and scheduling."""

from copy import deepcopy
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from scripts.ci import verification
from tools.testing import run_tool_tests


def discover(root, rows, detailed=False):
    from scripts.ci.verification_inventory import inventory

    return inventory(root, rows, detailed=detailed)


class InventoryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = verification.ROOT
        cls.rows = verification.obligations(cls.root, profile="release") + [{"id": "arm-empty"}]
        cls.workers = {row["id"]: row for row in cls.rows}

    def test_full_declarations_keep_consumers_and_workloads_separate(self):
        found = discover(self.root, self.rows)
        self.assertEqual(found.keys(), self.workers.keys())
        identities = [item for worker in found.values() for item in worker["instances"]]
        self.assertEqual(len(identities), len(set(identities)))
        self.assertFalse(any(str(self.root) in name for name in identities))
        self.assertIn("arm-empty/cmake/package/verification/common_components/f407.toml",
                      identities)
        self.assertIn("sdk/arm/f407 common components", identities)
        self.assertIn("sdk/native/native common components", identities)
        self.assertIn("robot/uart_only-f407", identities)
        self.assertIn("esp-hosted/esp32s3/psram", identities)
        self.assertIn("esp-hosted/esp32c3/spi", identities)
        self.assertIn("docs/zh_CN", identities)
        self.assertIn("docs/en", identities)
        for suite, directory in {**run_tool_tests.CI_SUITES,
                                 "documentation": "tools/documentation"}.items():
            expected = {p.relative_to(self.root).as_posix()
                        for p in (self.root / directory).rglob("test_*.py")}
            prefix = "module/" + suite + "/"
            self.assertEqual({name.removeprefix(prefix)
                              for name in identities if name.startswith(prefix)}, expected)
        self.assertCountEqual(found["integration"]["deferred"],
                              ["unittest/integration", "unittest/freertos"])
        self.assertCountEqual(found["tools"]["deferred"],
                              ["unittest/testing", "unittest/configure", "unittest/ci"])
        for name in ("tools", "integration", "docs", "native-debug", "cppcheck", "tidy"):
            self.assertTrue(found[name]["deferred"])

    def test_fixtures_survive_rescheduling_and_duplicates_fail(self):
        groups = deepcopy([row for row in self.rows if row["id"].startswith("provider-")])

        def members():
            found = discover(self.root, groups)
            return sorted(case for worker in found.values() for case in worker["instances"])

        expected = members()
        self.assertEqual(len(expected), sum(case["commands"][0].count("--fixture")
                                            for row in groups for case in row["cases"]))
        groups[0]["cases"], groups[1]["cases"] = groups[1]["cases"], groups[0]["cases"]
        self.assertEqual(members(), expected)
        groups[0]["cases"].append(groups[1]["cases"][0])
        with self.assertRaisesRegex(ValueError, "duplicate"):
            members()

    def test_hosted_tools_belong_to_the_worker_once_for_any_selection(self):
        row = self.workers["esp-hosted"]
        for reports in (row["reports"][:1], row["reports"]):
            with self.subTest(reports=reports):
                rows = [{**row, "reports": reports}]
                modules = discover(self.root, rows)["esp-hosted"]
                self.assertIn("module/esp-idf/tools/esp_idf/test_generate.py", modules["instances"])
                self.assertEqual(modules["deferred"], ["unittest/esp-idf"])
                cases = discover(self.root, rows, True)["esp-hosted"]
                self.assertFalse(cases["deferred"])
                self.assertIn("unittest/esp-idf/test_generate.HostedTests.test_variants",
                              cases["instances"])
                self.assertIn("unittest/esp-idf/test_identity.IdentityTests.test_exact_pins",
                              cases["instances"])
                self.assertGreaterEqual(len(cases["instances"]), len(reports) + 17)

    def test_no_unknown_empty_or_duplicate_workers(self):
        style = self.workers["style"]
        for invalid in ([], [{}], [style, style], [{"id": "unknown"}],
                        [{**style, "runner": "invented"}],
                        [{**style, "runner": "assembly", "cases": []}],
                        [{"id": "native-other"}], [{"id": "provider-1", "cases": []}],
                        [{"id": "provider-1", "cases": [
                            {"name": "x", "preset": "", "commands": [["missing"]]}]}],
                        [{"id": "style"}],
                        [{"id": "esp-hosted", "reports": []}]):
            with self.subTest(rows=invalid), self.assertRaises(ValueError):
                discover(self.root, invalid)

    def test_detailed_python_discovery_preserves_missing_and_conflicting_evidence(self):
        rows = [self.workers["docs"]]
        with patch.object(run_tool_tests, "discover_modules", return_value=("a", "b")), \
                patch.object(run_tool_tests, "discover_cases") as cases:
            cases.return_value = {"a": ["A.method"], "b": ["B.method"]}
            docs = discover(self.root, rows, True)["docs"]
            cases.assert_called_once_with("documentation")
            self.assertEqual(docs["deferred"], [])
            self.assertIn("unittest/documentation/B.method", docs["instances"])
            for invalid in ({"a": ["A.method"]}, {"a": ["X"], "b": ["X"]}):
                cases.return_value = invalid
                with self.assertRaises(ValueError):
                    discover(self.root, rows, True)

    def test_python_inventory_cannot_mix_checkouts(self):
        with tempfile.TemporaryDirectory() as temp, self.assertRaises(ValueError):
            discover(Path(temp), [self.workers["tools"]])
        with patch.object(run_tool_tests, "discover_modules", return_value=None), \
                self.assertRaises(ValueError):
            discover(self.root, [self.workers["tools"]])

    def test_native_lists_are_not_counts_or_successful_results(self):
        rows = [self.workers["native-debug"]]
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            self.assertTrue(discover(root, rows, True)["native-debug"]["deferred"])
            build = root / "build/native-debug"
            output = build / "tdd"
            output.mkdir(parents=True)
            google, independent = build / "google", build / "independent"
            google.touch()
            independent.touch()
            registration = dict(schema=1, executables=[str(google)],
                                standalone=[str(independent)])
            (build / "google-contracts.json").write_text(json.dumps(registration))
            tests = [dict(name=path.name, command=[str(path)]) for path in (google, independent)]
            plan = output / "ctest-plan.txt"
            plan.write_text(json.dumps(dict(tests=tests)))
            (output / "discovery-0.txt").write_text("Request.\n  Timeout\n  Release\n")
            found = discover(root, rows, True)["native-debug"]
            self.assertEqual(found, dict(instances=["native-debug/c/independent",
                                                    "native-debug/gtest/google/Request.Release",
                                                    "native-debug/gtest/google/Request.Timeout"],
                                         deferred=[]))
            tests[-1]["command"].append("fault")
            plan.write_text(json.dumps(dict(tests=tests)))
            changed = discover(root, rows, True)["native-debug"]
            self.assertNotEqual(found["instances"], changed["instances"])
            plan.write_text(json.dumps(dict(tests=tests[:1])))
            with self.assertRaises(ValueError):
                discover(root, rows, True)

    def test_static_context_ids_distinguish_options_and_ignore_order(self):
        rows = [self.workers["tidy"]]
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            path = root / "build/quality/clang-tidy.schedule.json"
            path.parent.mkdir(parents=True)
            self.assertTrue(discover(root, rows, True)["tidy"]["deferred"])
            contexts = [dict(source="core/time.c", context_id=letter * 64)
                        for letter in "ba"]
            path.write_text(json.dumps(dict(kind="tidy", contexts=contexts)))
            found = discover(root, rows, True)["tidy"]
            self.assertEqual(found["instances"], ["tidy/core/time.c/" + c * 64 for c in "ab"])
            self.assertEqual(found["deferred"], [])
            for kind, items in (("cppcheck", contexts), ("tidy", contexts * 2), ("tidy", [])):
                path.write_text(json.dumps(dict(kind=kind, contexts=items)))
                with self.assertRaises(ValueError):
                    discover(root, rows, True)
            contexts[0]["source"] = str(path)
            path.write_text(json.dumps(dict(kind="tidy", contexts=contexts)))
            with self.assertRaises(ValueError):
                discover(root, rows, True)
