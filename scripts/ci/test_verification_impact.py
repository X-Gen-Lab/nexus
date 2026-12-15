"""Use real Git objects on both sides and retain failures in shadow comparisons."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest import mock

from scripts.ci import verification_impact as impact


class ImpactTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.git("init", "-q")
        self.write("components/drive/CMakeLists.txt", "add_library(drive drive.c)")
        self.write("components/drive/drive.c", "int coefficient;")
        self.write("tests/behavior/core/flag.cpp", "int value;")
        self.write("docs/development/workflow.md", "An ordinary paragraph.\n")
        self.first = self.commit()

    def git(self, *args):
        return subprocess.check_output(
            ["git", "-c", "user.name=Fixture", "-c", "user.email=fixture@example.org", *args],
            cwd=self.root, text=True, env={k: v for k, v in os.environ.items()
                                         if not k.startswith("GIT_")}).strip()

    def write(self, path, body):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(body, encoding="utf8")

    def commit(self):
        self.git("add", ".")
        tree = self.git("write-tree")
        parent = ["-p", self.first] if hasattr(self, "first") else []
        head = self.git("commit-tree", tree, *parent, "-m", "fixture")
        self.git("update-ref", "HEAD", head)
        return head

    def select(self, base=None):
        head = self.commit()
        return impact.select(self.root, base or self.first, head, head, "push")

    def test_parent_mismatch_cannot_select_a_subset_of_hardware(self):
        self.write("boards/espressif/esp32/example.toml", 'target = "esp32"')
        head = self.commit()
        _, invalid = impact.select(self.root, self.first, head, head, "pull_request")
        self.assertTrue(invalid["changes"])
        self.assertFalse(invalid["history_verified"])
        _, valid = impact.select(self.root, self.first, head, head, "push")
        self.assertTrue(valid["history_verified"])

    def test_push_checkout_must_be_the_event_head_before_reducing_work(self):
        self.write("tests/behavior/core/flag.cpp", "int another;")
        checkout = self.commit()
        scope, selection = impact.select(self.root, self.first, self.first, checkout, "push")
        self.assertFalse(selection["history_verified"])
        self.assertTrue(scope["tooling"])
        self.assertEqual(selection["mode"], "full")

    def test_only_a_documentation_change_needs_the_prose_proof(self):
        with mock.patch.object(impact, "codeql_scope", wraps=impact.codeql_scope) as proof:
            self.write("docs/development/workflow.md", "More prose.\n")
            self.assertEqual(self.select()[1]["mode"], "prose")
            proof.assert_called_once()
            proof.reset_mock()
            self.write("components/drive/drive.c", "int changed;")
            self.assertEqual(self.select()[1]["mode"], "full")
            proof.assert_not_called()

    def test_merge_resolution_cannot_hide_a_contribution(self):
        self.write("components/drive/drive.c", "int contributed;")
        head = self.commit()
        tree = self.git("rev-parse", self.first + "^{tree}")
        merge = self.git("commit-tree", tree, "-p", self.first, "-p", head,
                         "-m", "test: resolve contribution")
        self.git("update-ref", "HEAD", merge)
        scope, selection = impact.select(self.root, self.first, head, merge, "pull_request")
        self.assertTrue(selection["history_verified"])
        self.assertTrue(scope["tooling"])
        self.assertEqual(selection["mode"], "full")
        self.assertEqual([row["path"] for row in selection["changes"]],
                         ["components/drive/drive.c"])

    def test_rename_keeps_retired_owner_and_replacement(self):
        old = "components/drive/drive.c"
        new = "components/sense/read.c"
        self.write(new, (self.root / old).read_text())
        self.write("components/sense/CMakeLists.txt", "add_library(sense read.c)")
        (self.root / old).unlink()
        scope, change = self.select()
        paths = {row["path"]: row for row in change["changes"]}
        self.assertEqual(paths[old]["old"], "components/drive")
        self.assertIsNone(paths[old]["new"])
        self.assertEqual(paths[new]["new"], "components/sense")
        self.assertTrue(scope["tooling"])
        self.assertEqual(change["mode"], "full")

    def test_missing_base_unknown_input_and_executable_docs_expand(self):
        self.write("docs/development/workflow.md", "```sh\nnx build\n```\n")
        for base in (None, "d" * 40, "0" * 40):
            scope, change = self.select(base)
            self.assertTrue(scope["code"] and scope["tooling"])
            self.assertTrue(change["fallbacks"])
        self.write("future/unknown.md", "unknown role")
        self.assertTrue(self.select()[0]["tooling"])

    def test_prose_and_private_tests_use_reviewed_policy(self):
        self.write("docs/development/workflow.md", "Another ordinary paragraph.\n")
        self.assertEqual(self.select()[1]["mode"], "prose")
        self.write("docs/development/workflow.md", "An ordinary paragraph.\n")
        self.write("tests/behavior/core/flag.cpp", "int new_value;")
        scope, change = self.select()
        self.assertTrue(scope["code"])
        self.assertFalse(scope["tooling"])
        self.assertEqual(change["mode"], "behavior-test")

    def test_shadow_accounts_for_failed_contexts_and_non_execution(self):
        full = {"module:a": "passed", "module:b": "failed"}
        missed = impact.compare(full, {"module:a": "passed"})
        self.assertEqual(missed["missed_failures"], ["module:b"])
        self.assertTrue(missed["force_full"])
        self.assertTrue(impact.compare(full, {"module:b": "passed"})["force_full"])
        self.assertTrue(impact.compare({"x": "not_executed"}, {})["force_full"])
        self.assertFalse(impact.compare(full, full)["force_full"])
        self.assertFalse(impact.compare(full, {"module:b": "failed"})["force_full"])
        for extra in ({}, {"unknown": "passed"}):
            self.assertTrue(impact.compare(full, extra)["force_full"])

    def test_shadow_missing_evidence_is_not_a_measured_failure(self):
        full = {"a": "failed", "b": "cancelled", "c": "not_executed", "d": "passed"}
        report = impact.compare(full, {"d": "passed"})
        self.assertEqual(report["missed_failures"], ["a"])
        self.assertEqual(report["incomplete"], ["b", "c"])
        self.assertTrue(report["force_full"])
        report = impact.compare(full, {"a": "passed", "d": "cancelled"})
        self.assertEqual(report["disagreements"], ["a", "d"])
        self.assertEqual(report["incomplete"], ["b", "c", "d"])
        self.assertTrue(report["force_full"])


if __name__ == "__main__":
    unittest.main()
