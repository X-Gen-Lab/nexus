"""Exercise candidate-bound execution and evidence admission independently of CI colors."""

from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import unittest.mock as mock

from scripts.ci import verification as gate
from tools.evidence.common import atomic_json, load_json


class PolicyTests(unittest.TestCase):
    def test_ownership_and_full_qualification_are_not_prose_shortcuts(self):
        source = dict(checkout="1" * 40, head="1" * 40, tree="2" * 40, base="",
                      event="push", run_id="17", attempt="1", dirty=False)
        scope = dict(code=False, tooling=False, workflows=False, docs=True)
        impact = dict(mode="prose", changes=[])
        partial = gate.plan(source, scope, impact)
        self.assertEqual(partial["profile"], "pr")
        self.assertEqual(len(partial["policy"]["claims"]), 6)
        for profile in ("integration", "release"):
            with self.subTest(profile=profile):
                plan = gate.plan(source, scope, impact, profile=profile)
                self.assertFalse(plan["not_applicable"])
                rows = {row["id"]: row for row in plan["obligations"]}
                self.assertIn("arm-empty", rows)
                for name in ("esp-hosted", "arm-empty"):
                    self.assertTrue(rows[name]["estimated_seconds"], name)
                self.assertEqual(len(rows["esp-hosted"]["reports"]), 6)
                self.assertEqual(set(plan["policy"]["claims"]),
                                 {c for row in rows.values() for c in row["claims"]})
                self.assertIn("native-debug", rows["tidy"]["prerequisites"])
                self.assertTrue(all(row["runner"] for row in rows.values()))
                self.assertEqual(plan["policy"]["selection"], "shadow")
        developer = gate.plan(source, scope, impact, profile="developer")
        self.assertEqual([r["id"] for r in developer["obligations"]], ["native-debug"])
        self.assertTrue(developer["not_applicable"])
        self.assertGreater(len(developer["not_applicable"]), len(partial["not_applicable"]))
        with self.assertRaises(ValueError):
            gate.plan(source, scope, impact, profile="invented")

    def test_cli_hardware_never_inherits_local_software_success(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            command = [sys.executable, "-B", "scripts/ci/verification.py", "plan",
                       "--profile", "hardware", "--output", str(root), "--run-id", "18"]
            result = subprocess.run(command, cwd=gate.ROOT, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            plan = load_json(root / "plan.json")
            self.assertEqual(plan["profile"], "hardware")
            self.assertFalse(plan["obligations"])
            result = subprocess.run([*command[:3], "qualify", "--output", str(root),
                                     "--plan", gate.digest(plan)], cwd=gate.ROOT, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            summary = load_json(root / "decision.json")
            self.assertEqual(summary["verdict"], "BLOCKED")
            self.assertEqual(summary["physical_status"], "not_executed")
            for extra in (["--profile", "release"], ["--run-id", "777"], ["--attempt", "17"]):
                atomic_json(root / "decision.json", {"verdict": "PASS"})
                result = subprocess.run([*command[:3], "qualify", "--output", str(root),
                                         "--plan", gate.digest(plan), *extra],
                                        cwd=gate.ROOT, capture_output=True)
                self.assertIn(b"does not match", result.stderr)
                self.assertFalse((root / "decision.json").exists())

    def test_full_local_plan_starts_long_checks_before_short_independent_jobs(self):
        from scripts.ci.verification_run import _schedule

        scope = dict(code=True, docs=True, tooling=True, workflows=False)
        snapshot = dict(commit="1" * 40, dirty=False)
        for profile in ("integration", "release"):
            with mock.patch("tools.evidence.identity.observe_git_source", return_value=snapshot), \
                    mock.patch("scripts.ci.verification_impact.select",
                               return_value=(scope, dict(mode="full", history_verified=True))):
                plan = gate.local_plan(profile, "2" * 40, "1", "1")
            rows = plan["obligations"]
            needs, order = _schedule(rows)
            ready = [name for name in order if not needs[name]]
            self.assertEqual(ready[0], "native-debug")
            self.assertLess(ready.index("style"), ready.index("docs"))
            self.assertLess(ready.index("native-asan"), ready.index("sdk"))
            self.assertCountEqual(order, [row["id"] for row in rows])

    def test_only_assembly_commands_need_the_local_ci_identity(self):
        from scripts.ci.verification_run import _environment
        source = dict(checkout="a" * 40, run_id="11", attempt="2")
        with mock.patch.dict("os.environ", {}, clear=True):
            for name in ("provider-1", "arm-1", "feature-1"):
                self.assertEqual(_environment(gate.ROOT, name, 4, source)["GITHUB_RUN_ID"], "11")
            for name in ("tools", "sdk", "arm-empty"):
                self.assertNotIn("GITHUB_RUN_ID", _environment(gate.ROOT, name, 4, source))

    def test_tools_keep_the_prepared_compiler_or_path_discovery(self):
        from scripts.ci.verification_run import _environment
        for compiler in (None, "/opt/arm/bin/arm-none-eabi-gcc"):
            initial = {} if compiler is None else {"NEXUS_ARM_GCC": compiler}
            with self.subTest(compiler=compiler), mock.patch.dict("os.environ", initial, clear=True):
                env = _environment(gate.ROOT, "tools", 4, {})
                if compiler is None:
                    self.assertNotIn("NEXUS_ARM_GCC", env)
                else:
                    self.assertEqual(env["NEXUS_ARM_GCC"], compiler)

    def test_existing_receipts_cannot_hide_an_unmapped_obligation(self):
        with mock.patch.object(gate, "obligations", return_value=[
                dict(id="new-runner", job="docs", reports=["x"], revision="checkout")]):
            with self.assertRaisesRegex(ValueError, "runner"):
                gate.plan(dict(event="push"), dict(code=True, tooling=True, docs=True,
                                                   workflows=False), dict(mode="full"))

    def test_local_style_is_bound_to_the_frozen_base_and_workflow(self):
        from scripts.ci.verification_commands import commands
        base = "1" * 40
        with mock.patch("tools.evidence.identity.observe_git_source",
                        return_value=dict(commit="2" * 40, dirty=False)), mock.patch(
                "scripts.ci.verification_impact.select",
                return_value=(dict(code=True, docs=True, tooling=True, workflows=True),
                              dict(mode="full", history_verified=True, changes=[]))):
            plan = gate.local_plan("integration", base, "19", "1")
        local = {worker["id"]: worker for worker in plan["obligations"]}
        self.assertIn("tools", local["integration"]["prerequisites"])
        row, = [row for row in plan["obligations"] if row["id"] == "style"]
        with mock.patch.dict("os.environ", NEXUS_STYLE_BASE_REF="HEAD"):
            steps = commands(gate.ROOT, gate.ROOT / "build/out", row, 4)
        self.assertIn(base, steps[-1])
        self.assertTrue(any("scripts/ci/lint_workflows.py" in c for c in steps))
        self.assertTrue(any("nexus-commit-message" in c for c in steps))

    def test_empty_workload_honors_the_caller_budget(self):
        from scripts.ci import verification_run
        with tempfile.TemporaryDirectory() as folder, mock.patch(
                "scripts.ci.native_contracts.environment", return_value={"NEXUS_BUILD_JOBS": "8"}), \
                mock.patch("tools.testing.build_impact.frozen_assemblies",
                           return_value=("1" * 40, {"a": {}})), mock.patch(
                "tools.testing.arm_links.affected_arm_links",
                return_value=dict(assemblies=["a"], links=[{}])) as link, \
                mock.patch("scripts.ci.verification_run.digest", return_value="b" * 64):
            verification_run.arm(gate.ROOT, Path(folder) / "output", jobs=1)
            self.assertEqual(link.call_args.args[2]["NEXUS_BUILD_JOBS"], "1")


class StyleEvidenceTests(unittest.TestCase):
    def test_recorded_style_inputs_match_the_owned_source_set(self):
        from tools.evidence.common import digest
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            name = "owned.c"
            (root / name).write_bytes(b"int value;\n")
            path = root / "quality/style-gate.json"
            row = dict(id="style", reports=["quality/style-gate.json"])
            record = dict(path=name, source_sha256=digest(root / name))
            report = dict(status="passed", full_source_check=True, selection_scope="full",
                          source_files_checked=1, records=[record], errors=[])
            with mock.patch("scripts.tools.format.find_source_files", return_value=[root / name]):
                atomic_json(path, report)
                self.assertTrue(gate.read_reports(root, row, {}, root=root))
                for delta in (dict(records=[]), dict(records=[record, record]),
                              dict(records=[dict(record, source_sha256="0" * 64)]),
                              dict(source_files_checked=-1), dict(source_files_checked=True),
                              dict(errors=["unexpected failure"])):
                    atomic_json(path, dict(report, **delta))
                    with self.subTest(delta=delta), self.assertRaises(ValueError):
                        gate.read_reports(root, row, {}, root=root)


class ArmLinkTests(unittest.TestCase):
    def test_budget_pass_alone_does_not_prove_the_image_set(self):
        from scripts.ci.qualification import evidence
        from tools.evidence.common import digest, file_identity

        tree = "1" * 40
        source = dict(checkout="a" * 40, tree=tree)
        name = "profiles/example.toml"
        with tempfile.TemporaryDirectory() as tmp, mock.patch(
                "tools.testing.build_impact.frozen_assemblies", return_value=(tree, {name: {}})), \
                mock.patch("tools.testing.arm_links.linked_image", return_value=dict(part="F103")):
            root = Path(tmp)
            image = root / "build/affected-arm/profiles/example/bin/nexus_firmware.elf"
            image.parent.mkdir(parents=True)
            (root / name).parent.mkdir()
            (root / name).write_bytes(b"assembly")
            row = dict(assembly=name, part="F103")
            report = dict(tree=tree, assemblies=[name], links=[row])
            with self.assertRaises((ValueError, OSError)):
                evidence.check_links(root, source, report)
            products = {}
            for key, suffix in (("elf", ".elf"), ("binary", ".bin"),
                                ("map", ".map"), ("resources", ".resources.json")):
                path = image.with_suffix(suffix)
                path.write_bytes(b"initial")
                products[key] = file_identity(path)
            path = image.with_suffix(".manifest.json")
            manifest = dict(artifacts=products, assembly=file_identity(root / name))
            atomic_json(path, manifest)
            row["manifest_sha256"] = digest(path)
            with mock.patch("tools.measurement.artifacts.read_manifest", return_value=manifest), \
                    mock.patch("tools.measurement.artifacts.previous_link"):
                evidence.check_links(root, source, report)
                for suffix in (".bin", ".map", ".resources.json", ".manifest.json"):
                    pending = image.with_suffix(suffix)
                    saved = pending.read_bytes()
                    pending.write_bytes(b"changed")
                    with self.assertRaises(ValueError):
                        evidence.check_links(root, source, report)
                    pending.write_bytes(saved)


class SiteEvidenceTests(unittest.TestCase):
    def test_verified_site_needs_complete_commands_and_fresh_published_bytes(self):
        from tools.documentation import build, publication
        from tools.evidence.common import digest

        source = dict(checkout="a" * 40, tree="b" * 40)
        relative = "documentation/documentation-build.json"
        worker = dict(id="docs", reports=[relative])
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            folder = root / "documentation"
            site = folder / "site"
            for lang in ("en", "zh_CN", ""):
                (site / lang).mkdir(parents=True, exist_ok=True)
                (site / lang / "index.html").write_text("published")
            receipts = []
            for stage in ("doxygen", "gettext", "html-en", "html-zh_CN"):
                path = folder / "work" / (stage + ".attempts") / "1" / "receipt.json"
                path.parent.mkdir(parents=True)
                row = dict(stage="documentation-" + stage, command=[stage], outcome="completed",
                           exit_code=0, child_returncode=0, withdrawal_complete=True,
                           withdrawal_stable=True, withdrawn_processes=[])
                for stream in ("stdout", "stderr"):
                    transcript = path.with_name(stream + ".txt")
                    transcript.write_bytes(b"ok")
                    row[stream] = dict(bytes=2, sha256=digest(transcript))
                atomic_json(path, row)
                receipts.append(str(path))
            view = dict(schema_version=2, kind="nexus_documentation_build", mode="verify",
                        status="passed", scope="all", languages=["en", "zh_CN"],
                        source=dict(commit=source["checkout"], tree=source["tree"], dirty=False),
                        publication_id=publication.mark(site), files=build.inventory(site))
            atomic_json(folder / publication.PUBLISHED, view)
            report = dict(view, command_receipts=receipts, translations=dict(errors=[]),
                          source_check=dict(status="passed", errors=[]))
            atomic_json(root / relative, report)
            self.assertTrue(gate.read_reports(root, worker, source))
            for invalid in (receipts[:1], receipts[::-1], receipts + receipts[:1]):
                atomic_json(root / relative, dict(report, command_receipts=invalid))
                with self.assertRaises(ValueError):
                    gate.read_reports(root, worker, source)
            atomic_json(root / relative, report)
            atomic_json(path, dict(row, outcome="timed_out", exit_code=124))
            with self.assertRaises(ValueError):
                gate.read_reports(root, worker, source)
            atomic_json(path, row)
            (site / "zh_CN/index.html").write_text("changed")
            with self.assertRaises(ValueError):
                gate.read_reports(root, worker, source)


class ExecutionTests(unittest.TestCase):
    def setUp(self):
        from scripts.ci import verification_run
        from scripts.ci.qualification import evidence as qualification
        self.run_plan = verification_run.execute
        self.check = qualification.evaluate
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.output = Path(self.directory.name) / "attempt"
        self.root = Path(self.directory.name) / "source"
        self.root.mkdir()
        self.rows = [
            dict(id="quick", claims=["O01"], prerequisites=["changes"], reports=["quick.json"]),
            dict(id="other", claims=["O02"], prerequisites=["changes"], reports=["other.json"]),
            dict(id="last", claims=["O03"], prerequisites=["quick"], reports=["last.json"])]
        self.plan = dict(schema=1, kind="verification-plan", profile="integration",
                         policy=dict(claims={key: {} for key in ("O01", "O02", "O03")}),
                         source=dict(checkout="1" * 40, tree="2" * 40, dirty=False,
                                     run_id="84", attempt="1"), obligations=self.rows,
                         not_applicable={})
        self.exit_codes = {}

        def commands(root, output, row, jobs):
            name = row["id"]
            return [[sys.executable, "-B", "-c",
                     "from pathlib import Path\n"
                     "Path('build').mkdir(exist_ok=True)\n"
                     f"Path('build/{name}.json').write_text('{{}}')\n"
                     f"raise SystemExit({self.exit_codes.get(name, 0)})"]]

        def read_reports(build, row, source, *, root, window=None):
            self.assertEqual(root, self.root)
            return {name: gate.file_digest(build / name) for name in row["reports"]}

        for target, function in (("scripts.ci.verification_commands.commands", commands),
                                 ("scripts.ci.qualification.evidence.read_reports", read_reports)):
            patch = mock.patch(target, side_effect=function)
            patch.start()
            self.addCleanup(patch.stop)

    def run_once(self):
        self.run_plan(self.root, self.output, self.plan, jobs=2, workers=2)
        return self.check(self.root, self.output, self.plan)

    def local_cli(self, *args):
        self.plan["source"].update(base="", attempt="1")
        argv = ["verification", "execute", "--output", str(self.output),
                "--run-id", "84", "--jobs", "2", *args]
        with mock.patch.object(gate, "ROOT", self.root), mock.patch("sys.argv", argv), \
                mock.patch.object(gate, "local_plan", return_value=self.plan) as regen:
            status = gate.main()
        self.assertEqual(regen.call_args.args[0], self.plan["profile"])
        return status

    def test_default_dirty_developer_run_is_feedback_not_delivery(self):
        self.plan["profile"] = "developer"
        self.plan["source"]["dirty"] = True
        self.assertEqual(self.local_cli(), 0)
        decision = load_json(self.output / "decision.json")
        self.assertIs(decision.get("feedback_only"), True)
        self.assertEqual(decision["profile"], "developer")

    def test_integration_executes_directly_and_reports_elapsed_target(self):
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertEqual(self.local_cli("--profile", "integration"), 0)
        self.assertIn("within_target", output.getvalue())
        self.assertFalse(load_json(self.output / "decision.json").get("feedback_only"))

    def test_release_executes_only_the_frozen_plan_and_still_needs_review(self):
        self.plan["profile"] = "release"
        self.plan["source"].update(base="", attempt="1")
        sha = gate.digest(self.plan)
        args = ["--profile", "release"]
        for supplied in ([], ["--plan", sha]):
            with self.subTest(supplied=supplied), redirect_stderr(io.StringIO()) as diagnostic, \
                    self.assertRaises(SystemExit):
                self.local_cli(*args, *supplied)
            self.assertIn("frozen release plan", diagnostic.getvalue())
            self.assertFalse((self.output / "execution.json").exists())
        atomic_json(self.output / "plan.json", self.plan)
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            self.local_cli(*args, "--plan", "f" * 64)
        self.assertFalse((self.output / "execution.json").exists())
        self.assertEqual(self.local_cli(*args, "--plan", sha), 2)
        decision = load_json(self.output / "decision.json")
        self.assertEqual(decision["blocked"], ["independent cold reproduction",
                                               "independent release review"])

    def test_success_requires_fresh_exact_reports_and_raw_attempts(self):
        result = self.run_once()
        self.assertEqual(result["verdict"], "PASS", result)
        self.assertEqual(result["physical_status"], "not_executed")
        self.assertEqual(result["obligations"], 3)
        with self.assertRaises((FileExistsError, ValueError)):
            self.run_once()
        path = self.root / "build/last.json"
        path.write_text('{"unexpected": true}')
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "FAIL")
        path.unlink()
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "BLOCKED")
        path.write_text("{}")
        receipt = next(self.output.rglob("receipt.json"))
        data = load_json(receipt)
        data["child_returncode"] = 11
        atomic_json(receipt, data)
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "FAIL")

    def test_exact_prepared_plan_can_be_executed_once(self):
        atomic_json(self.output / "plan.json", self.plan)
        self.assertEqual(self.run_once()["verdict"], "PASS")
        with self.assertRaises((FileExistsError, ValueError)):
            self.run_once()

    def test_unfinished_attempt_cannot_conceal_failure_or_stale_report(self):
        self.assertEqual(self.run_once()["verdict"], "PASS")
        path = self.output / "execution.json"
        actual = load_json(path)
        actual["results"][1]["status"] = "blocked"
        actual["results"][1]["exit_code"] = 15
        atomic_json(path, actual)
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "FAIL")

    def test_command_receipts_cannot_be_relabelled_for_another_run(self):
        self.assertEqual(self.run_once()["verdict"], "PASS")
        path = self.output / "execution.json"
        actual = load_json(path)
        self.plan["source"]["run_id"] = "99"
        actual.update(plan=gate.digest(self.plan), source=self.plan["source"])
        atomic_json(self.output / "plan.json", self.plan)
        atomic_json(path, actual)
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "FAIL")

    def test_republishing_an_old_native_runtime_is_not_a_new_execution(self):
        self.plan["obligations"] = [dict(id="native-debug", runner="ctest", claims=["O03"],
                                         prerequisites=[], reports=["native-debug.json"])]
        script = ("from pathlib import Path\nPath('build').mkdir()\n"
                  "Path('build/native-debug.json').write_text('{\"runtime_ns\":[1,2]}')")
        command = [sys.executable, "-B", "-c", script]
        with mock.patch("scripts.ci.verification_commands.commands", return_value=[command]):
            self.assertEqual(self.run_once()["verdict"], "FAIL")

    def test_unplanned_attempt_is_not_an_implicit_retry(self):
        self.assertEqual(self.run_once()["verdict"], "PASS")
        atomic_json(self.output / "logs/retry/0.attempts/old/receipt.json", {"exit_code": 2})
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "FAIL")

    def test_missing_duplicate_wrong_candidate_and_false_green(self):
        self.assertEqual(self.run_once()["verdict"], "PASS")
        actual = self.output / "execution.json"
        saved = load_json(actual)
        for change in ("missing", "repeated", "unknown", "failed", "other-plan",
                       "no-command", "wrong-time", "bad-source"):
            with self.subTest(change=change):
                attempt = deepcopy(saved)
                rows = attempt["results"]
                if change == "missing":
                    rows.pop()
                elif change == "repeated":
                    rows.append(rows[0])
                elif change == "unknown":
                    rows[0]["status"] = "skipped"
                elif change == "failed":
                    rows[0]["status"] = "fail"
                elif change == "other-plan":
                    attempt["plan"] = "a" * 64
                elif change == "no-command":
                    rows[0]["commands"] = []
                elif change == "wrong-time":
                    rows[0]["started_ns"] = rows[0]["finished_ns"] + 1
                else:
                    attempt["source"]["tree"] = "3" * 40
                atomic_json(actual, attempt)
                self.assertNotEqual(self.check(self.root, self.output, self.plan)["verdict"], "PASS")

    def test_failed_upstream_blocks_only_descendants_and_keeps_true_exit(self):
        self.exit_codes["quick"] = 7
        self.assertEqual(self.run_once()["verdict"], "FAIL")
        data = load_json(self.output / "execution.json")
        rows = {r["id"]: r for r in data["results"]}
        self.assertEqual(rows["quick"]["exit_code"], 7)
        self.assertEqual(rows["last"]["status"], "blocked")
        self.assertEqual(rows["other"]["status"], "pass")
        self.assertFalse((self.root / "build/last.json").exists())

    def test_unfinished_release_or_dirty_candidate_cannot_pass(self):
        self.plan["profile"] = "release"
        self.assertEqual(self.run_once()["verdict"], "BLOCKED")
        self.plan["source"]["dirty"] = True
        self.assertNotEqual(self.check(self.root, self.output, self.plan)["verdict"], "PASS")

    def test_cycles_and_unbounded_allocations_fail_before_execution(self):
        self.rows[0]["prerequisites"] = ["last"]
        with self.assertRaises(ValueError):
            self.run_once()
        self.rows[0]["prerequisites"] = []
        with self.assertRaises(ValueError):
            self.run_plan(self.root, self.output, self.plan, jobs=1, workers=2)
        self.assertFalse((self.root / "build").exists())

    def test_pending_receipts_are_not_failures_or_complete(self):
        self.assertEqual(self.run_once()["verdict"], "PASS")
        path = self.output / "execution.json"
        actual = load_json(path)
        del actual["finished_ns"]
        actual["results"][1] = dict(id="other", status="running")
        atomic_json(path, actual)
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "BLOCKED")

    def test_failed_receipt_with_a_new_label_has_no_execution_credit(self):
        self.assertEqual(self.run_once()["verdict"], "PASS")
        path = self.output / "execution.json"
        actual = load_json(path)
        actual["results"][1]["status"] = "skipped"
        atomic_json(path, actual)
        self.assertEqual(self.check(self.root, self.output, self.plan)["verdict"], "FAIL")
