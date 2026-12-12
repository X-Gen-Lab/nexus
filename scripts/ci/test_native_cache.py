"""Native cache isolation and observed, per-attempt cache measurements."""
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock

import yaml


ROOT = Path(__file__).resolve().parents[2]
ACTION = ROOT / ".github/actions/native-cache/action.yml"


class NativeCacheAction(unittest.TestCase):
    def test_only_same_repo_pull_requests_can_restore_compiler_objects(self):
        self.assertTrue(ACTION.is_file(), "Native PR cache action is missing")
        action = yaml.load(ACTION.read_text(), Loader=yaml.BaseLoader)
        prepare, restore, start = action["runs"]["steps"]
        self.assertEqual(prepare["if"], "github.event_name == 'pull_request' && "
                         "github.event.pull_request.head.repo.full_name == github.repository")
        for step in restore, start:
            self.assertEqual(step["if"], "steps.prepare.outputs.key != ''")
        self.assertIn("tools/dev/dependencies.py ccache-prepare", prepare["run"])
        self.assertIn("CCACHE_NODIRECT=1", prepare["run"])
        self.assertIn("CCACHE_NOINODECACHE=1", prepare["run"])
        self.assertIn("CCACHE_CONFIGPATH=/dev/null", prepare["run"])
        self.assertIn("CCACHE_STATSLOG=", prepare["run"])
        self.assertNotIn("CCACHE_SLOPPINESS", prepare["run"])
        self.assertIn("--print-stats --format=json", start["run"])
        self.assertTrue(restore["uses"].startswith("actions/cache@"))
        self.assertEqual(restore["with"]["path"], "build/compiler-cache")
        prefix = restore["with"]["restore-keys"]
        self.assertIn("github.event.pull_request.number", prefix)
        self.assertIn("steps.prepare.outputs.key", prefix)
        self.assertEqual(restore["with"]["key"], prefix + "${{ github.sha }}")
        self.assertNotIn("\n", prefix)


class NativeCacheEvidence(unittest.TestCase):
    def setUp(self):
        from scripts.ci import native_cache
        self.cache = native_cache
        temporary = self.enterContext(tempfile.TemporaryDirectory())
        self.directory = Path(temporary).resolve() / "native-debug" / "ccache"
        self.directory.mkdir(parents=True)
        self.enterContext(mock.patch.dict(os.environ, {
            "GITHUB_SHA": "a" * 40, "GITHUB_RUN_ID": "65", "GITHUB_RUN_ATTEMPT": "2"}))
        self.identity = {"commit": "a" * 40, "run": "65", "attempt": "2",
                         "preset": "native-debug", "namespace": "b" * 64}
        (self.directory / "identity.json").write_text(json.dumps(self.identity))

    def test_key_separates_sanitizer_compiler_passes_sysroot_and_policy(self):
        tools = [self.directory / name for name in ("cc", "c++", "cc1", "cc1plus", "as")]
        policy = self.directory / "policy"
        for path in [*tools, policy]:
            path.write_text(path.name)

        def key(preset="native-debug", sysroot="/"):
            return self.cache.namespace(preset, tools, sysroot, [policy])

        baseline = key()
        self.assertEqual(key(), baseline)
        self.assertNotEqual(key(sysroot="/other"), baseline)
        self.assertEqual(len({key(preset) for preset in (
            "native-debug", "native-asan", "native-tsan", "native-release")}), 4)
        for path in [*tools, policy]:
            path.write_text("changed")
            self.assertNotEqual(key(), baseline, path.name)
            path.write_text(path.name)

    def test_restored_history_cannot_inflate_this_builds_hit_rate(self):
        before = {"files_in_cache": 12, "preprocessed_cache_hit": 400}
        current = {"preprocessed_cache_hit": 3, "cache_miss": 1,
                   "direct_cache_hit": 0, "preprocessed_cache_miss": 1}
        result = self.cache.measurement(before, current)
        self.assertEqual(result["cache_state"], "warm")
        self.assertEqual(result["cacheable_calls"], 4)
        self.assertEqual(result["hit_rate"], 0.75)
        before["files_in_cache"] = 0
        self.assertEqual(self.cache.measurement(before, current)["cache_state"], "cold")

    def test_missing_empty_or_weakened_observations_are_rejected(self):
        before = {"files_in_cache": 0}
        current = {"preprocessed_cache_hit": 0, "cache_miss": 1, "direct_cache_hit": 0}
        for data in ({}, {**current, "cache_miss": 0}, {**current, "cache_miss": -1},
                     {**current, "direct_cache_hit": 1}, {**current, "cache_miss": True}):
            with self.subTest(data=data), self.assertRaises(ValueError):
                self.cache.measurement(before, data)
        with self.assertRaises(ValueError):
            self.cache.measurement({}, current)

    def test_rejects_old_run_even_with_valid_counters(self):
        (self.directory / "before.json").write_text('{"files_in_cache": 1}')
        counters = {"direct_cache_hit": 0, "preprocessed_cache_hit": 1, "cache_miss": 0}
        with mock.patch.object(self.cache.subprocess, "check_output",
                               return_value=json.dumps(counters).encode()) as run:
            for field in ("attempt", "run", "commit", "preset"):
                (self.directory / "identity.json").write_text(
                    json.dumps({**self.identity, field: "old"}))
                with self.subTest(field=field), self.assertRaisesRegex(ValueError, "identity"):
                    self.cache.report(self.directory)
            run.assert_not_called()
        self.assertFalse((self.directory / "report.json").exists())

    def test_report_reads_only_the_current_log_and_preserves_raw_counters(self):
        (self.directory / "before.json").write_text('{"files_in_cache": 0}')
        counters = {"direct_cache_hit": 0, "preprocessed_cache_hit": 2,
                    "cache_miss": 3, "unsupported_compiler_option": 4}
        with mock.patch.object(self.cache.subprocess, "check_output",
                               return_value=json.dumps(counters).encode()) as run:
            self.cache.report(self.directory)
        command = run.call_args.args[0]
        self.assertIn("--print-log-stats", command)
        self.assertIn("--format=json", command)
        self.assertEqual(Path(run.call_args.kwargs["env"]["CCACHE_STATSLOG"]),
                         self.directory / "calls.log")
        evidence = json.loads((self.directory / "report.json").read_bytes())
        self.assertEqual(evidence["identity"], self.identity)
        self.assertEqual(evidence["counters"], counters)
        self.assertEqual(evidence["hit_rate"], 0.4)
        self.assertFalse(evidence["qualification"])
