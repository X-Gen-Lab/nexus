"""Test the actual Actions plan and failure propagation between assemblies."""

import json
import os
from pathlib import Path
import shlex
import tempfile
from unittest import TestCase, mock

import yaml


ROOT = Path(__file__).resolve().parents[2]


def workflow(name):
    path = ROOT / ".github/workflows" / (name + ".yml")
    return yaml.load(path.read_text(), Loader=yaml.BaseLoader)


class AssemblyScheduling(TestCase):
    def test_provider_estimates_cannot_select_or_retire_cases(self):
        from scripts.ci import assembly_chunks as chunks

        def inventory():
            return sorted((case for group in chunks.plan(ROOT).values() for case in group),
                          key=lambda case: case.name)

        expected = inventory()
        for estimates in ({}, {"can_assembly": 1, "retired": 10},
                          {name: 0 for name in chunks.PROVIDER_SECONDS},
                          {name: 400 - cost for name, cost in chunks.PROVIDER_SECONDS.items()}):
            with self.subTest(weights=len(estimates)), \
                    mock.patch.object(chunks, "PROVIDER_SECONDS", estimates):
                self.assertEqual(inventory(), expected)

    def test_provider_shards_preserve_every_command_and_output(self):
        from scripts.ci import assembly_chunks as chunks

        selection = chunks.select(ROOT)
        expected = [case for cases in chunks.plan(ROOT).values() for case in cases]
        for count in (1, 3, 7, 100):
            with self.subTest(count=count):
                groups = chunks.schedule(selection, provider_shards=count)
                providers = [group for name, group in groups.items() if name.startswith("provider-")]
                self.assertEqual(len(providers), min(count, 57))
                self.assertTrue(all(groups.values()))
                self.assertCountEqual([case for group in groups.values() for case in group],
                                      expected)
        with self.assertRaises(ValueError):
            chunks.schedule(selection, provider_shards=0)

    def test_incomplete_or_duplicate_schedule_is_rejected_before_dispatch(self):
        from scripts.ci import assembly_chunks as chunks

        selection = chunks.select(ROOT)
        with self.assertRaises(ValueError):
            chunks.schedule(selection + selection[:1])
        names = [case.name for group in chunks.plan(ROOT).values() for case in group
                 if not case.preset]
        for members in (names[:-1], names + names[:1], names[:-1] + names[:1]):
            with self.subTest(length=len(members)), mock.patch.object(
                    chunks.scheduling, "distribute", return_value=[dict(members=members)]):
                with self.assertRaises(ValueError):
                    chunks.schedule(selection)

    def test_plan_keeps_all_three_scopes_and_fresh_artifacts(self):
        jobs = workflow("build-matrix")["jobs"]
        self.assertIn("assemblies", jobs)
        job = jobs["assemblies"]
        self.assertEqual(job["strategy"]["fail-fast"], "false")
        self.assertNotIn("reference-plan", jobs)
        self.assertIn("fromJSON(inputs.assemblies)", job["strategy"]["matrix"])
        caller = workflow("ci")["jobs"]
        self.assertIn("steps.filter.outputs.assemblies",
                      caller["changes"]["outputs"]["assemblies"])
        self.assertIn("needs.changes.outputs.assemblies",
                      caller["build-test"]["with"]["assemblies"])
        setup, = [s for s in job["steps"] if s.get("uses") == "./.github/actions/setup-build"]
        self.assertIn("matrix.chunk", setup["with"]["chunk"])
        self.assertIn("matrix.digest", setup["with"]["digest"])
        action = yaml.load((ROOT / ".github/actions/setup-build/action.yml").read_bytes(),
                           Loader=yaml.BaseLoader)
        preset, batch = [s for s in action["runs"]["steps"]
                         if "--allow-network" in s.get("run", "")]
        self.assertEqual(preset["if"], "inputs.preset != ''")
        self.assertEqual(batch["if"], "inputs.preset == ''")
        self.assertEqual(batch["env"], {"CHUNK": "${{ inputs.chunk }}",
                                        "DIGEST": "${{ inputs.digest }}"})
        self.assertEqual(shlex.split(batch["run"].replace("\\\n", " ")), [
            ".venv/bin/python", "scripts/ci/assembly_chunks.py", "prepare",
            "--chunk", "$CHUNK", "--digest", "$DIGEST", "--allow-network"])
        worker, = [s for s in job["steps"] if "assembly_chunks.py" in s.get("run", "")]
        self.assertEqual(shlex.split(worker["run"]), [
            ".venv/bin/python", "scripts/ci/assembly_chunks.py", "run",
            "--chunk", "$CHUNK", "--digest", "$DIGEST"])
        self.assertEqual(worker["env"], {"CHUNK": "${{ matrix.chunk }}",
                                         "DIGEST": "${{ matrix.digest }}"})
        self.assertIn("matrix.preset", str(job))
        upload, = [s for s in job["steps"] if "upload-artifact" in s.get("uses", "")]
        self.assertEqual(upload["if"], "always()")
        self.assertIn("matrix.paths", upload["with"]["path"])
        self.assertIn("assembly-results", upload["with"]["path"])
        self.assertEqual(upload["with"]["if-no-files-found"], "error")

        from scripts.ci import assembly_chunks as chunks
        plan = chunks.plan(ROOT)
        self.assertEqual(plan, chunks.plan(ROOT))
        self.assertEqual(len([k for k in plan if k.startswith("provider-")]), 7)
        items = [c for group in plan.values() for c in group]
        self.assertEqual(len(items), len({c.name for c in items}))
        self.assertEqual(len(items), len({c.directory for c in items}))
        self.assertEqual(len(items), 57 + 12 + 6)
        expected = {f"fixture-io-evolution-{name}" for name in (
            "f407-spi-dma-transaction", "f407-spi-transaction", "f407-uart7e2",
            "f407-uart9n1", "native-uart9n1", "f407-uart-stream-profile",
            "f407-adc-stream-profile", "f407-uart9n1-probe",
            "native-spi-dma-transaction", "f407zg-eth-frames",
            "native-time-pair", "native-time-empty")}
        self.assertEqual({c.name for c in items if c.name.startswith("fixture-")},
                         expected)
        matrix = chunks.matrix(chunks.contracts(plan))["include"]
        self.assertLess(len(matrix), 20)
        self.assertCountEqual([row["chunk"] for row in matrix], plan.keys())

        def modules(name):
            row = chunks.dependencies.preset_selection(ROOT, name)
            return chunks.dependencies.required_submodules(
                row["scope"], row["family"], row["backend"], components=row["components"])

        for row in matrix:
            group = plan[row["chunk"]]
            self.assertEqual(row["digest"], chunks.digest(group))
            for case in group:
                self.assertIn(case.directory + "/", row["paths"].splitlines())
                if row["chunk"].startswith("provider-"):
                    self.assertEqual(row["preset"], "")
                else:
                    self.assertEqual(modules(row["preset"]), modules(case.preset))

    def test_plan_resolves_each_preset_selection_once(self):
        from scripts.ci import assembly_chunks as chunks
        select = chunks.dependencies.preset_selection
        with mock.patch.object(chunks.dependencies, "preset_selection", wraps=select) as calls:
            plan = chunks.plan(ROOT)
        expected = [c.preset for name, group in plan.items()
                    if not name.startswith("provider-") for c in group]
        self.assertCountEqual([c.args[1] for c in calls.call_args_list], expected)

    def test_provider_chunk_prepares_only_the_union_of_its_actual_assemblies(self):
        from scripts.ci import assembly_chunks as chunks
        from tools.dev import dependencies

        group = [chunks.provider(ROOT, name) for name in
                 ("multi_controller_assembly", "stm32f1_lwip_ipv4")]
        expected = set(dependencies.required_submodules("arm", "stm32f4", "freertos"))
        expected.update(dependencies.required_submodules(
            "arm", "stm32f1", "baremetal", components=["network"]))
        with mock.patch.object(dependencies, "_inspect_sources", return_value=[]) as inspect, \
                mock.patch("tools.maintenance.freertos_transport.verify") as verify:
            report = chunks.prepare_providers(ROOT, group, chunks.digest(group))
            self.assertEqual(inspect.call_count, 1)
            self.assertCountEqual(inspect.call_args.args[1], expected)
            verify.assert_called_once()
            self.assertEqual(report["status"], "verified")
            self.assertFalse(report["network_authorized"])
            self.assertEqual(len(report["assemblies"]),
                             sum(c.commands[0].count("--fixture") for c in group))
        with mock.patch.object(dependencies, "_inspect_sources") as inspect:
            with self.assertRaisesRegex(ValueError, "plan"):
                chunks.prepare_providers(ROOT, group, "0" * 64, allow_network=True)
            with self.assertRaises(ValueError):
                chunks.prepare_providers(ROOT, [], chunks.digest([]))
            inspect.assert_not_called()

    def test_invalid_profile_cannot_authorize_source_preparation(self):
        from tools.dev import dependencies

        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(dependencies, "_inspect_sources", return_value=[]) as inspect:
            assembly = Path(tmp) / "bad.toml"
            for components in ('{network = true}', '[["network"]]', '["unknown"]'):
                assembly.write_text('board = "stm32f103rb_nucleo"\nbackend = "baremetal"\n'
                                    f'components = {components}\n')
                with self.subTest(components=components), self.assertRaises(ValueError):
                    dependencies.prepare_assemblies(ROOT, [assembly])
            inspect.assert_not_called()

    def test_features_require_the_actual_native_time_targets(self):
        from scripts.ci.assembly_chunks import plan
        jobs = {case.name: case for group in plan(ROOT).values() for case in group}
        for kind in ("empty", "pair"):
            case = jobs["fixture-io-evolution-native-time-" + kind]
            self.assertIn(f"bin/nexus_rtc_lptim_{kind}_generated_test", case.required)
            self.assertNotIn("bin/io_evolution_fixture", case.required)

    def test_native_retains_time_and_memory_receipts_alongside_cache_activity(self):
        job = workflow("build-matrix")["jobs"]["native"]
        upload, = [s for s in job["steps"] if "upload-artifact" in s.get("uses", "")]
        self.assertIn("build/quality/developer-commands/", upload["with"]["path"])
        self.assertIn("/ccache/", upload["with"]["path"])
        self.assertNotIn("compiler-cache", upload["with"]["path"])
        self.assertIn("-DNEXUS_COMPILER_CACHE=", str(job))
        self.assertIn("native_cache.py report", str(job))
        self.assertNotIn("native-cache", str(workflow("security")))

    def test_static_analyzers_run_independently_without_fail_fast(self):
        job = workflow("quality-checks")["jobs"]["static-analysis"]
        self.assertEqual(job["strategy"]["fail-fast"], "false")
        self.assertCountEqual(job["strategy"]["matrix"]["analyzer"],
                              ["tidy", "cppcheck"])
        upload, = [s for s in job["steps"] if "upload-artifact" in s.get("uses", "")]
        self.assertIn("matrix.analyzer", upload["with"]["name"])
        for tool in ("tidy", "cppcheck"):
            step, = [s for s in job["steps"]
                     if "quality_tools.py " + tool in s.get("run", "")]
            self.assertEqual(step["if"], f"matrix.analyzer == '{tool}'")

    def test_only_superseded_pull_requests_share_cancellation_group(self):
        for name in ("ci", "security"):
            concurrency = workflow(name)["concurrency"]
            self.assertIn("github.workflow", concurrency["group"])
            self.assertIn("github.event.pull_request.number", concurrency["group"])
            self.assertIn("github.run_id", concurrency["group"])
            self.assertIn("github.event_name == 'pull_request'",
                          concurrency["cancel-in-progress"])


class ChunkExecution(TestCase):
    def setUp(self):
        from scripts.ci import assembly_chunks
        self.runner = assembly_chunks
        temporary = tempfile.TemporaryDirectory(prefix="chunk work ")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def case(self, name, *codes):
        path = "build/" + name
        commands = []
        for code in codes:
            program = ("from pathlib import Path\n"
                       f"p = Path({path!r})\n"
                       "p.mkdir(exist_ok=True, parents=True)\n"
                       f"(p/'output').write_text('result')\n"
                       f"print('code {code}')\nraise SystemExit({code})")
            commands.append(("-c", program))
        return self.runner.Case(name, "native-debug", path, commands, ("output",))

    def execute(self, cases):
        return self.runner.execute(self.root, cases, self.runner.digest(cases))

    def report(self):
        return json.loads((self.root / "build/assembly-results/report.json").read_text())

    def test_isolated_output_keeps_case_locations_and_rejects_stale_evidence(self):
        case = self.case("firmware", 0)
        expected = self.runner.digest([case])
        output = self.root / "reports" / "arm-1"
        args = ["assembly_chunks.py", "run", "--chunk", "arm-1",
                "--digest", expected, "--output", str(output)]
        with mock.patch.object(self.runner, "ROOT", self.root), \
                mock.patch.object(self.runner, "plan", return_value={"arm-1": [case]}), \
                mock.patch("sys.argv", args):
            self.assertEqual(self.runner.main(), 0)
            self.assertTrue((output / "assembly-results/report.json").is_file())
            self.assertTrue((self.root / case.directory / "output").is_file())
            self.assertFalse((self.root / "build/assembly-results").exists())
            with self.assertRaises((FileExistsError, ValueError)):
                self.runner.main()
        for path in (Path("relative"), self.root / case.directory / "inside",
                     self.root / "archive"):
            if path.name == "archive":
                path.mkdir()
                (path / "assembly-evidence.tgz").write_bytes(b"old")
            with self.subTest(output=path), self.assertRaises(ValueError):
                self.runner.execute(self.root, [case], expected, output=path)

    def test_source_and_attempt_are_bound_to_each_report(self):
        identity = {"GITHUB_SHA": "a" * 40, "GITHUB_RUN_ID": "100",
                    "GITHUB_RUN_ATTEMPT": "2"}
        with mock.patch.dict(os.environ, identity):
            cases = [self.case("fixture", 0)]
            self.assertEqual(self.runner.execute(
                self.root, cases, self.runner.digest(cases), chunk="arm-3"), 0)
        report = self.report()
        self.assertEqual(report["chunk"], "arm-3")
        self.assertEqual(report["source"], "a" * 40)
        self.assertEqual(report["run_id"], "100")
        self.assertEqual(report["attempt"], "2")

    def test_stale_middle_build_does_not_block_later_cases(self):
        (self.root / "build/stale").mkdir(parents=True)
        cases = [self.case(name, 0) for name in ("first", "stale", "last")]
        self.assertNotEqual(self.execute(cases), 0)
        rows = self.report()["results"]
        self.assertEqual([row["status"] for row in rows], ["PASS", "FAIL", "PASS"])
        self.assertEqual(rows[1]["exits"], [])
        self.assertIn("fresh", rows[1]["error"])

    def test_middle_failure_keeps_neighbors_and_stops_dependent_commands(self):
        cases = [self.case("first", 0), self.case("bad", 7, 0),
                 self.case("last", 0, 0)]
        self.assertNotEqual(self.execute(cases), 0)
        rows = self.report()["results"]
        self.assertEqual([row["name"] for row in rows], ["first", "bad", "last"])
        self.assertEqual([row["exits"] for row in rows], [[0], [7], [0, 0]])
        self.assertEqual([row["status"] for row in rows], ["PASS", "FAIL", "PASS"])
        receipts = list((self.root / "build/assembly-results").rglob("receipt.json"))
        self.assertEqual(len(receipts), 4)
        self.assertIn(7, [json.loads(path.read_text())["exit_code"] for path in receipts])

    def test_cancelled_work_cannot_establish_success(self):
        cases = [self.case("cancel", 130), self.case("future", 0)]
        self.assertNotEqual(self.execute(cases), 0)
        rows = self.report()["results"]
        self.assertEqual([row["status"] for row in rows], ["CANCELLED", "NOT_EXECUTED"])

    def test_wrong_plan_empty_duplicate_and_stale_execution_fail_closed(self):
        good = self.case("valid", 0)
        with self.assertRaises(ValueError):
            self.runner.execute(self.root, [good], "0" * 64)
        for cases in ([], [good, good]):
            with self.assertRaises(ValueError):
                self.execute(cases)
        self.assertEqual(self.execute([good]), 0)
        with self.assertRaises((FileExistsError, ValueError)):
            self.execute([good])

    def test_no_arguments_cannot_mean_successful_execution(self):
        with mock.patch("sys.argv", ["assembly_chunks.py"]):
            with self.assertRaises(SystemExit) as error:
                self.runner.main()
            self.assertNotEqual(error.exception.code, 0)

    def test_zero_exit_without_required_output_is_a_failure(self):
        case = self.runner.Case("missing", "native-debug", "build/missing",
                                [("-c", "pass")], ("output",))
        self.assertNotEqual(self.execute([case]), 0)
        self.assertEqual(self.report()["results"][0]["status"], "MISSING")
