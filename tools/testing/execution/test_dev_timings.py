"""Receipt costs retain failures without adding overlapping wall time."""

from contextlib import redirect_stdout
import hashlib
import io
import json
from pathlib import Path
import tempfile
import unittest

from tools.dev import timings


class DeveloperTimingTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)

    def receipt(self, name, start, finish, outcome="completed", exit_code=0,
                command=None):
        directory = self.root / (name + ".attempts") / "one"
        directory.mkdir(parents=True)
        raw = {}
        for channel in ("stdout", "stderr"):
            path = directory / (channel + ".txt")
            path.write_bytes(b"")
            raw[channel] = {"path": str(path), "bytes": 0,
                            "sha256": hashlib.sha256(b"").hexdigest()}
        data = {"schema": 1, "stage": name, "started_ns": start,
                "finished_ns": finish,
                "duration_seconds": (finish - start) / 1e9,
                "outcome": outcome, "exit_code": exit_code,
                "command": command or ["ctest"], **raw}
        path = directory / "receipt.json"
        path.write_text(json.dumps(data))
        return path

    def summary(self, paths=None):
        return timings.summarize(paths or [self.root])

    def test_targets_are_advisory_inclusive_and_exclude_release(self):
        for name, limit in (("module", 30), ("incremental", 180), ("commit", 300),
                            ("pr-warm", 900), ("pr-cold", 1500), ("integration", 4500)):
            with self.subTest(name=name):
                self.assertEqual(timings.latency(name, limit, True)["status"], "within_target")
                self.assertEqual(timings.latency(name, limit + .1, True)["status"], "over_target")
                self.assertEqual(timings.latency(name, 1, False)["status"], "unavailable")
        for args in (("release", 1, True), ("module", -1, True), ("module", True, True),
                     ("module", float("nan"), True), ("module", 10 ** 400, True),
                     ("module", 2, "yes")):
            with self.subTest(args=args), self.assertRaises(ValueError):
                timings.latency(*args)

    def test_selected_elapsed_includes_gaps_and_never_rewards_a_failed_attempt(self):
        self.receipt("compile", 0, 2_000_000_000)
        self.receipt("link", 1_000_000_000, 3_000_000_000)
        self.receipt("test", 29_000_000_000, 31_000_000_000)
        self.assertNotIn("latency", self.summary())
        result = timings.summarize([self.root], target="module")
        self.assertEqual(result["observed_wall_seconds"], 5)
        self.assertEqual(result["latency"], dict(target="module", elapsed_seconds=31,
                                                limit_seconds=30, status="over_target"))
        self.receipt("failed", 32_000_000_000, 33_000_000_000, exit_code=1)
        budget = timings.summarize([self.root], target="incremental")["latency"]
        self.assertEqual(budget["status"], "unavailable")
        self.assertEqual(budget["elapsed_seconds"], 33)

    def test_commit_requires_a_complete_git_commit_command(self):
        one = self.receipt("commit", 0, 1000, command=["git", "commit", "-m", "example"])
        self.assertEqual(timings.summarize([one], target="commit")["latency"]["status"],
                         "within_target")
        step = self.receipt("hook", 1, 2, command=["pre-commit", "run"])
        dry = self.receipt("dry", 0, 3, command=["git", "commit", "--dry-run"])
        short = self.receipt("short", 0, 4, command=["git", "commit", "--short"])
        for paths in ([step], [dry], [short], [one, step]):
            with self.subTest(paths=paths), self.assertRaises(ValueError):
                timings.summarize(paths, target="commit")
        for index, option in enumerate(("--no-verify", "-n", "-nm", "--porcelain=v2")):
            skipped = self.receipt(f"skip{index}", 0, 4, command=["git", "commit", option])
            with self.subTest(option=option), self.assertRaises(ValueError):
                timings.summarize([skipped], target="commit")

    def test_integration_requires_one_complete_outer_invocation(self):
        run = ["python", "-B", "scripts/ci/verification.py", "execute"]
        valid = self.receipt("full", 0, 1000, command=[*run, "--profile", "integration"])
        self.assertEqual(timings.summarize([valid], target="integration")["latency"]["status"],
                         "within_target")
        for index, command in enumerate((["ctest", "-R", "test"], [*run, "--profile", "release"],
                                         ["echo", *run[2:], "--profile=integration"],
                                         [*run, "--profile=integration", "--profile=developer"],
                                         [*run, "--profile=integration", "--help"])):
            partial = self.receipt(f"child{index}", 0, 4, command=command)
            with self.subTest(command=command), self.assertRaises(ValueError):
                timings.summarize([partial], target="integration")

    def workflow(self, filename, **values):
        path = self.root / filename
        data = dict(name="CI", id=10, head_sha="a" * 40, event="pull_request",
                    status="completed", conclusion="success",
                    created_at="2026-12-16T06:01:00Z", updated_at="2026-12-16T06:12:00Z")
        path.write_text(json.dumps({**data, **values}))
        return path

    def test_pr_wall_includes_queue_and_overlaps_without_blocking_the_cli(self):
        ci = self.workflow("ci.json")
        security = self.workflow("security.json", name="Security Analysis", id=11,
                                 created_at="2026-12-16T06:00:00Z",
                                 updated_at="2026-12-16T06:16:00Z")
        output = self.root / "result.json"
        with redirect_stdout(io.StringIO()) as console:
            code = timings.main(["--target", "pr-warm", str(ci), str(security),
                                 "--json", str(output)])
        self.assertEqual(code, 0)
        self.assertIn("over_target", console.getvalue())
        result = json.loads(output.read_text())
        self.assertFalse(result["qualification"])
        self.assertEqual(result["latency"]["elapsed_seconds"], 960)
        cold = timings.summarize([security, ci], target="pr-cold")
        self.assertEqual(cold["latency"]["status"], "within_target")
        single = timings.summarize([ci], target="pr-warm")
        self.assertEqual(single["latency"]["elapsed_seconds"], 660)

    def test_pr_rejects_unrelated_and_unfinished_workflows_cannot_meet_target(self):
        ci = self.workflow("ci.json")
        security = self.workflow("security.json", name="Security Analysis", id=11)
        other = self.workflow("other", id=11, name="Security Analysis", head_sha="b" * 40)
        duplicate = self.workflow("duplicate", name="Security Analysis")
        for items in ([security], [ci, ci], [ci, other], [ci, duplicate]):
            with self.subTest(items=items), self.assertRaises(ValueError):
                timings.summarize(items, target="pr-warm")
        for change in ({"event": "push"}, {"created_at": "2026-12-16T06:01:00"},
                       {"repository": {"id": "unknown"}}, {"pull_requests": [{}]},
                       {"updated_at": "2026-12-16T05:01:00Z"}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                timings.summarize([self.workflow("bad", **change)], target="pr-warm")
        for change in ({"status": "in_progress", "conclusion": None},
                       {"conclusion": "cancelled"}, {"conclusion": "failure"}):
            run = self.workflow("bad", **change)
            result = timings.summarize([run], target="pr-warm")
            self.assertEqual(result["latency"]["status"], "unavailable")

    def test_same_head_cannot_mix_known_repositories_or_pr_numbers(self):
        for key, first, second in (("repository", {"id": 4}, {"id": 5}),
                                   ("pull_requests", [{"number": 5}], [{"number": 6}])):
            ci = self.workflow("ci", **{key: first})
            audit = self.workflow("audit", id=11, name="Security Analysis", **{key: second})
            with self.subTest(key=key), self.assertRaises(ValueError):
                timings.summarize([ci, audit], target="pr-warm")

    def test_parallel_attempts_have_union_wall_time_and_keep_failure_cost(self):
        self.receipt("test", 1_000_000_000, 4_000_000_000)
        self.receipt("compile", 2_000_000_000, 5_000_000_000,
                     "timed_out", 124, ["cmake", "--build", "build"])
        result = self.summary()
        self.assertEqual(result["observed_wall_seconds"], 4)
        self.assertEqual(result["cumulative_attempt_seconds"], 6)
        self.assertEqual(result["outcomes"], {"completed": 1, "timed_out": 1})
        self.assertEqual(result["phases"]["compile"]["failed"], 1)
        self.assertIsNone(result["cpu_seconds"])
        self.assertIsNone(result["peak_rss_bytes"])
        self.assertFalse(result["qualification"])

    def test_latest_view_and_explicit_path_do_not_count_attempt_twice(self):
        path = self.receipt("test", 0, 1_000_000_000)
        view = self.root / "latest.command.json"
        view.write_text(json.dumps({"attempt_receipt": str(path)}))
        result = self.summary([self.root, path, view])
        self.assertEqual(result["attempt_count"], 1)
        self.assertEqual(result["cumulative_attempt_seconds"], 1)

    def test_summary_does_not_read_or_verify_raw_output(self):
        path = self.receipt("test", 0, 1)
        path.with_name("stdout.txt").write_bytes(b"changed")
        path.with_name("stderr.txt").unlink()
        result = self.summary()
        self.assertEqual(result["attempt_count"], 1)
        self.assertFalse(result["qualification"])

    def test_parent_alias_is_one_attempt_without_hiding_symlink_components(self):
        path = self.receipt("test", 0, 1_000_000_000)
        alias = path.parent / ".." / path.parent.name / path.name
        result = self.summary([path, alias])
        self.assertEqual(result["attempt_count"], 1)
        self.assertEqual(result["cumulative_attempt_seconds"], 1)
        link = self.root / "alias"
        link.symlink_to(path.parent, target_is_directory=True)
        with self.assertRaisesRegex(ValueError, "symlink"):
            self.summary([link / ".." / path.parent.name / path.name])

    def test_running_attempt_is_incomplete_without_invented_elapsed_cost(self):
        path = self.receipt("compile", 0, 1)
        data = json.loads(path.read_text())
        data.update(outcome="running", finished_ns=None,
                    duration_seconds=None, exit_code=None)
        path.write_text(json.dumps(data))
        result = self.summary()
        self.assertEqual(result["incomplete_attempts"], 1)
        self.assertEqual(result["observed_wall_seconds"], 0)
        self.assertIsNone(result["attempts"][0]["duration_seconds"])
        budget = timings.summarize([path], target="module")["latency"]
        self.assertEqual(budget["status"], "unavailable")
        self.assertIsNone(budget["elapsed_seconds"])

    def test_inconsistent_duration_or_false_success_is_rejected(self):
        path = self.receipt("test", 0, 1_000_000_000)
        data = json.loads(path.read_text())
        for change in ({"duration_seconds": -1}, {"outcome": "running"}):
            path.write_text(json.dumps({**data, **change}))
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.summary()

    def test_empty_input_does_not_establish_a_baseline(self):
        with self.assertRaisesRegex(ValueError, "receipt"):
            self.summary()

    def test_resource_samples_preserve_scope_without_summing_nested_cpu(self):
        outer = self.receipt("outer", 0, 4_000_000_000)
        inner = self.receipt("inner", 1_000_000_000, 3_000_000_000)
        usage = {"method": "linux_wait4",
                 "scope": "waited_process_and_reaped_descendants",
                 "user_cpu_seconds": 0.5, "system_cpu_seconds": 0.25,
                 "maximum_process_rss_bytes": 4096}
        for path in (outer, inner):
            data = json.loads(path.read_text())
            path.write_text(json.dumps({**data, "resource_usage": usage}))
        result = self.summary()
        self.assertEqual(result["measured_resource_attempts"], 2)
        self.assertEqual(result["attempts"][0]["resource_usage"], usage)
        self.assertIsNone(result["cpu_seconds"])
        self.assertIsNone(result["peak_rss_bytes"])
        self.assertEqual(result["maximum_observed_process_rss_bytes"], 4096)

    def test_malformed_resource_sample_cannot_become_an_observation(self):
        path = self.receipt("test", 0, 1_000_000_000)
        original = json.loads(path.read_text())
        usage = {"method": "linux_wait4",
                 "scope": "waited_process_and_reaped_descendants",
                 "user_cpu_seconds": 0.5, "system_cpu_seconds": 0.25,
                 "maximum_process_rss_bytes": 4096}
        for change in ({"user_cpu_seconds": -1},
                       {"system_cpu_seconds": float("nan")},
                       {"maximum_process_rss_bytes": True},
                       {"scope": "whole_parallel_tree"}):
            path.write_text(json.dumps({**original,
                                        "resource_usage": {**usage, **change}}))
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.summary()




if __name__ == "__main__":
    unittest.main()
