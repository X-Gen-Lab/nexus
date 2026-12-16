"""Cross-check the actual reusable workflow leaves with the executable ledger."""

import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

import yaml

from scripts.ci import verification

ROOT = Path(__file__).resolve().parents[2]


def workflow(name):
    return yaml.load((ROOT / ".github/workflows" / (name + ".yml")).read_bytes(),
                     Loader=yaml.BaseLoader)


class LedgerIntegration(unittest.TestCase):
    def test_parallel_workers_execute_their_own_complete_suites(self):
        from tools.testing.run_tool_tests import CI_SUITES

        job = workflow("enterprise-tools")["jobs"]["tooling"]
        self.assertEqual(job["strategy"]["fail-fast"], "false")
        self.assertEqual(job["strategy"]["matrix"], {"worker": ["tools", "integration"]})
        self.assertNotIn("needs", job)
        steps = job["steps"]
        self.assertEqual(steps[-1]["with"]["worker"], "${{ matrix.worker }}")
        evidence, = [s for s in steps if s.get("id") == "evidence"]
        self.assertIn("matrix.worker", evidence["with"]["name"])
        rows = {r["id"]: r for r in verification.obligations(ROOT)}
        executed = []
        for name in job["strategy"]["matrix"]["worker"]:
            self.assertEqual(rows[name]["prerequisites"], ["changes"])
            commands = [s["run"] for s in steps if s.get("if") == f"matrix.worker == '{name}'"]
            suites = re.findall(r"--suite\s+(\w+)", "\n".join(commands))
            self.assertEqual(rows[name]["reports"], [f"quality/tools-{s}.json" for s in suites])
            executed.extend(suites)
        self.assertCountEqual(executed, CI_SUITES)

    def test_history_cache_contains_costs_only_outside_current_reports(self):
        steps = workflow("enterprise-tools")["jobs"]["tooling"]["steps"]
        restore, = [s for s in steps if s.get("uses", "").startswith("actions/cache@")]
        options = restore["with"]
        self.assertEqual(options["path"], "${{ runner.temp }}/nexus-tool-times")
        self.assertIn("matrix.worker", options["restore-keys"])
        self.assertTrue(options["key"].startswith(options["restore-keys"]))
        export, = [s["run"] for s in steps if "module_durations_seconds" in s.get("run", "")]
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            quality = work / "build/quality"
            quality.mkdir(parents=True)
            costs = dict(suite="testing", module_durations_seconds={"old.py": 12.0})
            original = dict(costs, status="passed", executed=1, duration_seconds=12.5,
                            history_hits=1, first_submitted=["old.py"])
            report = quality / "tools-testing.json"
            report.write_text(json.dumps(original))
            program = export.split("<<'PY'\n", 1)[1].rsplit("\nPY", 1)[0]
            subprocess.run([sys.executable, "-c", program], cwd=work,
                           env={**os.environ, "RUNNER_TEMP": temporary},
                           check=True, capture_output=True)
            hint = work / "nexus-tool-times" / report.name
            self.assertEqual(json.loads(hint.read_bytes()), costs)
            self.assertEqual(json.loads(report.read_bytes()), original)

    def test_all_called_workers_issue_after_upload(self):
        jobs = workflow("ci")["jobs"]
        leaves = set()
        for job in ("build-test", "docs", "tool-contracts", "code-quality"):
            self.assertIn("needs.changes.outputs.plan", jobs[job]["with"]["plan"])
            name = Path(jobs[job]["uses"]).stem
            called = workflow(name)
            self.assertEqual(called["on"]["workflow_call"]["inputs"]["plan"]["type"], "string")
            for label, worker in called["jobs"].items():
                steps = worker["steps"]
                receipt = steps[-1]
                self.assertEqual(receipt["uses"], "./.github/actions/verification-result")
                self.assertIn("steps.evidence.outputs.artifact-digest", receipt["with"]["sha256"])
                self.assertIn("steps.evidence.outputs.artifact-id", receipt["with"]["artifact"])
                upload, = [s for s in steps[:-1] if s.get("id") == "evidence"]
                self.assertEqual(upload["with"]["if-no-files-found"], "error")
                worker_id = receipt["with"]["worker"]
                if label == "sdk-consumers":
                    self.assertIn("build/wheels/*.whl", upload["with"]["path"].splitlines())
                if label == "assemblies":
                    names = list(verification.assembly_chunks.plan(ROOT))
                elif "matrix." in worker_id:
                    names, = worker["strategy"]["matrix"].values()
                else:
                    names = [worker_id]
                for leaf in names:
                    self.assertNotIn(leaf, leaves)
                    leaves.add(leaf)
        self.assertNotIn("cppcheck", leaves)
        self.assertIn("tidy", leaves)
        self.assertEqual(leaves, {r["id"] for r in verification.obligations(ROOT)})
        steps = jobs["status-check"]["steps"]
        self.assertTrue(any("verification.py gate" in step.get("run", "") for step in steps))
        self.assertTrue(any("actions/download-artifact@" in step.get("uses", "") for step in steps))

    def test_hosted_events_and_full_software_qualification_have_distinct_analysis(self):
        scope = dict(code=True, docs=True, tooling=True, workflows=True)
        impact = dict(mode="full", changes=[])
        for event in ("pull_request", "push", "merge_group", "schedule", "workflow_dispatch"):
            plan = verification.plan(dict(event=event), scope, impact)
            hosted = {row["id"] for row in plan["obligations"]}
            self.assertIn("tidy", hosted)
            self.assertNotIn("cppcheck", hosted, event)
        for profile in ("developer", "integration", "fast", "release"):
            plan = verification.plan(dict(event="push"), scope, impact, profile=profile)
            rows = {row["id"]: row for row in plan["obligations"]}
            if profile == "release":
                self.assertEqual(set(rows), hosted | {"cppcheck", "arm-empty"})
                self.assertIn("native-debug", rows["cppcheck"]["prerequisites"])
                self.assertEqual(rows["cppcheck"]["reports"], ["quality/cppcheck.schedule.json"])
            else:
                self.assertNotIn("cppcheck", rows, profile)
                if profile != "developer":
                    self.assertEqual(set(rows), hosted | {"arm-empty"})

    def test_local_cli_recomputes_plan_and_rejects_incomplete_receipts(self):
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary)
            command = [sys.executable, "-B", "scripts/ci/verification.py"]
            args = ["--output", str(path), "--base", "0" * 40, "--run-id", "19", "--attempt", "1"]
            output = path / "github-output"
            subprocess.run([*command, "plan", *args, "--github-output", str(output)],
                           check=True, cwd=ROOT, capture_output=True)
            plan = json.loads((path / "plan.json").read_bytes())
            values = dict(line.split("=", 1) for line in output.read_text().splitlines())
            matrix = json.loads(values["assemblies"])["include"]
            cases = {row["id"]: row for row in plan["obligations"] if "cases" in row}
            self.assertCountEqual([item["chunk"] for item in matrix], cases)
            for item in matrix:
                obligation = cases[item["chunk"]]
                self.assertEqual(item["digest"], obligation["assembly"])
                self.assertEqual(item["preset"], obligation["cases"][0]["preset"])
                self.assertEqual(item["paths"].splitlines(),
                                 [case["directory"] + "/" for case in obligation["cases"]])
            sha = verification.digest(plan)
            for i, row in enumerate(plan["obligations"]):
                receipt = verification.result(row, plan["source"], sha, str(i + 1),
                                              f"{i + 1:064x}", {k: "f" * 64 for k in row["reports"]})
                target = path / "receipts" / ("verification-" + row["id"]) / "result.json"
                target.parent.mkdir(parents=True)
                target.write_text(json.dumps(receipt))
            check = [*command, "gate", *args, "--plan", sha]
            subprocess.run(check, check=True, cwd=ROOT, capture_output=True)
            summary = path / "summary.json"
            self.assertEqual(json.loads(summary.read_bytes())["status"], "passed")
            target.unlink()
            target.parent.rmdir()
            fail = subprocess.run(check, cwd=ROOT, capture_output=True)
            self.assertNotEqual(fail.returncode, 0)
            self.assertIn(b"missing results", fail.stderr)
            self.assertFalse(summary.exists())
