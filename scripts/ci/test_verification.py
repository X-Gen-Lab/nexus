"""Fail closed across the exact plan, execution, consumer and evidence identities."""

from copy import deepcopy
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from scripts.ci import verification as gate


class VerificationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.origin = dict(base="1" * 40, head="2" * 40, checkout="3" * 40,
                          tree="4" * 40, run_id="16", attempt="2", event="pull_request")
        cls.plan = gate.plan(cls.origin, {"code": True, "docs": False, "tooling": True,
                                         "workflows": False}, {"mode": "full", "changes": []})
        cls.results = []
        # Workers derive their contracts independently of the planner's selection reasons.
        for index, row in enumerate(gate.obligations(gate.ROOT)):
            reports = {key: "f" * 64 for key in row["reports"]}
            cls.results.append(gate.result(row, cls.origin, gate.digest(cls.plan),
                                           str(index + 1), f"{index + 1:064x}", reports))

    def test_aggregate_covers_concrete_workers_and_source_roles(self):
        result = gate.aggregate(self.plan, self.results)
        self.assertEqual(result["status"], "passed")
        self.assertEqual(len(result["results"]), 27)
        self.assertEqual(sum(len(r.get("cases", ())) for r in self.plan["obligations"]), 75)
        self.assertEqual({row["id"] for row in self.results if row["checkout"] == "2" * 40},
                         {"style", "sdk"})

    def test_tool_and_integration_receipts_are_individually_mandatory(self):
        workers = {r["id"]: r for r in self.results}
        for name, suites in (("tools", ("ci", "configure", "testing")),
                             ("integration", ("integration", "freertos"))):
            self.assertCountEqual(workers[name]["reports"],
                                  [f"quality/tools-{suite}.json" for suite in suites])
            with self.assertRaisesRegex(ValueError, "missing results"):
                gate.aggregate(self.plan, [r for r in self.results if r["id"] != name])
        bad = deepcopy(workers)
        bad["integration"]["reports"] = bad["tools"]["reports"]
        with self.assertRaisesRegex(ValueError, "incomplete report set"):
            gate.aggregate(self.plan, bad.values())

    def test_hosted_impact_uses_assembly_ownership_and_expands_shared_changes(self):
        def selected(*paths, mode="full", event="pull_request"):
            impact = dict(mode=mode, history_verified=True,
                          changes=[dict(path=name) for name in paths])
            return gate.hosted_reports(gate.ROOT, event, impact)

        full = selected()
        self.assertEqual(len(full), 6)
        row, = [r for r in self.plan["obligations"] if r["id"] == "esp-hosted"]
        self.assertEqual(row["reports"], full)
        self.assertEqual(selected("boards/espressif/esp32c3/spi.toml"),
                         ["esp-hosted/esp32c3/spi/report.json"])
        self.assertEqual(len(selected("soc/espressif/facts/esp32s3.json")), 2)
        self.assertEqual(selected("boards/espressif/esp32c3/spi.toml",
                                  "boards/espressif/esp32/board.json"),
                         ["esp-hosted/esp32/example/report.json",
                          "esp-hosted/esp32c3/spi/report.json"])
        for path in ("core/src/time.c", "cmake/SharedSources.cmake",
                     "dependencies/esp-idf.lock.json", "soc/espressif/facts/removed.json",
                     "boards/espressif/esp32c3/retired.toml", "future/input"):
            self.assertEqual(selected("boards/espressif/esp32c3/spi.toml", path), full)
        self.assertEqual(selected("boards/espressif/esp32c3/spi.toml", event="schedule"), full)
        partial = dict(mode="full", history_verified=False,
                       changes=[dict(path="boards/espressif/esp32c3/spi.toml")])
        self.assertEqual(gate.hosted_reports(gate.ROOT, "pull_request", partial), full)
        self.assertEqual(selected("tests/behavior/esp_os/hosted_test.cpp",
                                  mode="behavior-test"), [])

    def test_hosted_report_requires_real_artifacts_and_exact_assembly(self):
        relative = "esp-hosted/esp32c3/example/report.json"
        row = dict(id="esp-hosted", reports=[relative])
        with tempfile.TemporaryDirectory() as name:
            build = Path(name)
            path = build / relative
            path.parent.mkdir(parents=True)
            assembly = gate.ROOT / "boards/espressif/esp32c3/example.toml"
            config = (path.parent / "config/sdkconfig.json")
            config.parent.mkdir(parents=True)
            config.write_text('{"IDF_TARGET":"esp32c3","FREERTOS_NUMBER_OF_CORES":1}')
            resolved = path.parent / "esp-idf/nexus/bindings/resolved.json"
            resolved.parent.mkdir(parents=True)
            identity = dict(target="esp32c3", assembly_sha256=gate.file_digest(assembly),
                            sdkconfig_sha256=gate.file_digest(config),
                            board_sha256=gate.file_digest(assembly.with_name("board.json")),
                            soc_sha256=gate.file_digest(gate.ROOT / "soc/espressif/facts/esp32c3.json"))
            resolved.write_text(json.dumps(identity))
            files = {}
            for entry in ("hosted_check.elf", "hosted_check.map", "hosted_check.bin",
                          "bootloader/bootloader.elf", "bootloader/bootloader.bin",
                          "partition_table/partition-table.bin", "compile_commands.json",
                          "esp-idf/nexus/bindings/resolved.json", "config/sdkconfig.json"):
                file = path.parent / entry
                file.parent.mkdir(parents=True, exist_ok=True)
                if not file.exists():
                    file.write_text(entry)
                files[entry] = dict(bytes=file.stat().st_size, sha256=gate.file_digest(file))
            lock = gate.load_json(gate.ROOT / "dependencies/esp-idf.lock.json")
            report = dict(status="passed", target="esp32c3", source=self.origin["checkout"],
                          source_tree=self.origin["tree"], dirty=False,
                          provenance=dict(commit=self.origin["checkout"], tree=self.origin["tree"],
                                          dirty=False, root=str(gate.ROOT), submodules=[]),
                          physical_qualification="not_executed",
                          memory={".iram0.text": 3, ".dram0.bss": 4},
                          sdk_commit=lock["commit"], artifacts=files,
                          app=dict(units=10, compiler="a"*64, owners={
                              "call_start_cpu0": "esp_system", "vTaskStartScheduler": "freertos",
                              "app_main": "main", "nx_idf_attach": "nexus",
                              "nx_idf_detach": "nexus", "nx_os_now_us": "nexus",
                              "esp_timer_get_time": "esp_timer", "nx_arch_critical_enter": "nexus"}),
                          boot=dict(units=7, compiler="a"*64, owners={"call_start_cpu0": "main"}))
            path.write_text(json.dumps(report))
            with self.assertRaisesRegex(ValueError, "budget"):
                gate.read_reports(build, row, self.origin)
            from scripts.ci import esp_budget
            label, policy = esp_budget.hosted_policy(gate.ROOT, assembly)
            policy.update(config=identity["sdkconfig_sha256"], tool=report["app"]["compiler"])
            policy_lookup = mock.patch.object(esp_budget, "hosted_policy", return_value=(label, policy))
            policy_lookup.start()
            self.addCleanup(policy_lookup.stop)
            sample = dict(policy, sections=report["memory"], physical_qualification="not_executed",
                          files={name: entry["sha256"] for name, entry in files.items()
                                 if name.startswith("hosted_check.")},
                          sizes=dict(flash_image=files["hosted_check.bin"]["bytes"], data=0, bss=4,
                                     noinit=0, internal_static=4, external_static=0, iram=3,
                                     rodata=0, flash_text=0))
            budget = dict(records={label: sample}, units="bytes", budgets_checked=[label],
                          ceilings=policy["ceilings"], assembly_sha256=identity["assembly_sha256"])
            memory = path.parent / "memory.json"

            def publish(record):
                memory.write_text(json.dumps(record))
                report["budget_sha256"] = gate.file_digest(memory)
                path.write_text(json.dumps(report))

            for key, value in (("units", "KB"), ("budgets_checked", []), ("records", {}),
                               ("assembly_sha256", "b" * 64), ("ceilings", {"iram": 3})):
                with self.subTest(key=key), self.assertRaises(ValueError):
                    publish({**budget, key: value})
                    gate.read_reports(build, row, self.origin)
            for key, value in (("sizes", {**sample["sizes"], "iram": 2}), ("files", {}),
                               ("sections", {".iram0.text": 1}), ("tool", "b" * 64),
                               ("config", "d" * 64), ("physical_qualification", "passed")):
                with self.subTest(key=key), self.assertRaises(ValueError):
                    publish({**budget, "records": {label: {**sample, key: value}}})
                    gate.read_reports(build, row, self.origin)
            publish(budget)
            with self.assertRaisesRegex(ValueError, "hosted tool"):
                gate.read_reports(build, row, self.origin)
            tools = build / "esp-hosted/tools-esp-idf.json"
            record = dict(suite="esp-idf", scope="full-tool-domain", status="passed",
                          discovered=1, executed=1, skipped=0, failures=0, errors=0,
                          expected_failures=0, unexpected_successes=0, case_ids=["test.ID"])
            inventory = mock.patch("tools.testing.run_tool_tests.discover_cases",
                                   return_value={"test.py": record["case_ids"]})
            inventory.start()
            self.addCleanup(inventory.stop)
            for change in ({"skipped": 1}, {"case_ids": ["other.ID"]}, {"suite": "ci"}, {}):
                tools.write_text(json.dumps({**record, **change}))
                report["tool_report_sha256"] = gate.file_digest(tools)
                path.write_text(json.dumps(report))
                if change:
                    with self.subTest(change=change), self.assertRaises(ValueError):
                        gate.read_reports(build, row, self.origin)
            self.assertTrue(gate.read_reports(build, row, self.origin))
            for key, value in (("memory", {}), ("memory", {"foo": True}), ("source", "f"*40),
                               ("target", "esp32"), ("sdk_commit", "a"*40), ("artifacts", {}),
                               ("provenance", {}), ("dirty", True), ("source_tree", "c"*40),
                               ("budget_sha256", "0" * 64),
                               ("tool_report_sha256", "0" * 64),
                               ("app", {}), ("boot", {**report["boot"], "compiler": "b"*64}),
                               ("app", {**report["app"], "owners": {"app_main": "main"}}),
                               ("physical_qualification", "passed")):
                with self.subTest(field=key), self.assertRaises(ValueError):
                    path.write_text(json.dumps({**report, key: value}))
                    gate.read_reports(build, row, self.origin)
            path.write_text(json.dumps(report))
            (path.parent / "hosted_check.bin").write_bytes(b"wrong")
            with self.assertRaises(ValueError):
                gate.read_reports(build, row, self.origin)
            (path.parent / "hosted_check.bin").write_text("hosted_check.bin")
            for key in ("assembly_sha256", "board_sha256", "soc_sha256"):
                resolved.write_text(json.dumps({**identity, key: "f" * 64}))
                files["esp-idf/nexus/bindings/resolved.json"]["sha256"] = gate.file_digest(resolved)
                path.write_text(json.dumps(report))
                with self.subTest(key=key), self.assertRaises(ValueError):
                    gate.read_reports(build, row, self.origin)

    def test_no_skip_empty_duplicate_or_extra_can_authorize(self):
        for rows in ([], self.results[:-1], self.results + self.results[:1],
                     self.results[:-1] + self.results[:1], self.results + [{}]):
            with self.assertRaises(ValueError):
                gate.aggregate(self.plan, rows)

    def test_worker_completion_order_cannot_change_qualification(self):
        self.assertEqual(gate.aggregate(self.plan, self.results[::-1]),
                         gate.aggregate(self.plan, self.results))

    def test_timing_history_never_defines_required_work(self):
        def selected(plan):
            tasks = {}
            for row in plan["obligations"]:
                if "cases" in row:
                    tasks.update((case["name"], case) for case in row["cases"])
                else:
                    tasks[row["id"]] = {k: v for k, v in row.items() if k != "estimated_seconds"}
            return tasks

        with mock.patch.object(gate, "WORKER_SECONDS", {}), \
                mock.patch.object(gate.assembly_chunks, "PROVIDER_SECONDS", {}):
            missing = gate.plan(self.origin, self.plan["scope"], self.plan["impact"])
        self.assertEqual(selected(missing), selected(self.plan))
        self.assertNotEqual(gate.digest(missing), gate.digest(self.plan))
        with self.assertRaises(ValueError):
            gate.aggregate(missing, self.results)

    def test_selection_reason_and_worker_contract_are_bound_separately(self):
        planned = deepcopy(self.plan)
        planned["obligations"][0]["reason"] = "different selection"
        with self.assertRaises(ValueError):
            gate.aggregate(planned, self.results)
        planned["obligations"][0]["prerequisites"] = []
        rows = deepcopy(self.results)
        for receipt in rows:
            receipt["plan"] = gate.digest(planned)
        with self.assertRaises(ValueError):
            gate.aggregate(planned, rows)

    def test_each_wrong_dimension_rejects(self):
        for field, value in (("id", "future"), ("schema", 2), ("plan", "1" * 64),
                             ("checkout", "0" * 40), ("run_id", "15"), ("attempt", "1"),
                             ("status", "cancelled"), ("status", "not_executed"),
                             ("artifact_id", "0"), ("artifact_sha256", "invalid"),
                             ("reports", {}), ("reports", {"extra": "1" * 64}),
                             ("contract", "2" * 64), ("unexpected", 1)):
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                rows = deepcopy(self.results)
                rows[0][field] = value
                gate.aggregate(self.plan, rows)

    def test_reused_artifact_or_stale_plan_fails(self):
        rows = deepcopy(self.results)
        rows[0]["artifact_id"] = rows[1]["artifact_id"]
        with self.assertRaises(ValueError):
            gate.aggregate(self.plan, rows)
        plan = deepcopy(self.plan)
        plan["source"]["base"] = "5" * 40
        with self.assertRaises(ValueError):
            gate.aggregate(plan, self.results)

    def test_docs_still_require_style_and_execution(self):
        p = gate.plan(self.origin, dict(code=False, docs=True, workflows=False, tooling=False),
                      {"mode": "prose", "changes": []})
        self.assertEqual({r["id"] for r in p["obligations"]}, {"style", "docs"})
        self.assertTrue(p["not_applicable"])
        with self.assertRaises(ValueError):
            gate.aggregate(p, [])

    def test_closed_report_cannot_be_just_an_empty_file(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            row = next(r for r in self.plan["obligations"] if r["id"] == "style")
            path = root / row["reports"][0]
            path.parent.mkdir(parents=True)
            for value in (b"", b"{}", b'{"status":"failed"}',
                          b'{"status":"failed","status":"passed"}', b'{"status":"passed"}'):
                path.write_bytes(value)
                with self.assertRaises(ValueError):
                    gate.read_reports(root, row, self.origin)

    def test_tool_receipts_require_complete_integer_counts(self):
        import hashlib
        cases = {"scripts/ci/test_worker.py": ["test_worker.Example.test_check"]}
        modules = {name: hashlib.sha256(json.dumps(ids).encode()).hexdigest()
                   for name, ids in cases.items()}
        report = dict(suite="ci", status="passed", scope="full-tool-domain",
                      discovered=1, executed=1, skipped=0, errors=0, failures=0,
                      modules=modules, case_ids=cases,
                      unexpected_successes=0, expected_failures=0)
        member = "quality/tools-ci.json"
        row = dict(id="tools", reports=[member])
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch("tools.testing.run_tool_tests.discover_cases",
                           return_value=cases, create=True):
            root = Path(tmp)
            path = root / member
            path.parent.mkdir()
            path.write_text(json.dumps(report))
            self.assertTrue(gate.read_reports(root, row, self.origin))
            for key, value in (("discovered", True), ("errors", False),
                               ("case_ids", None), ("modules", {}),
                               ("case_ids", {"scripts/ci/test_worker.py": ["swapped"]}),
                               ("modules", {"scripts/ci/test_worker.py": "a" * 64}),
                               ("expected_failures", 1), ("expected_failures", None)):
                record = dict(report)
                if value is None:
                    del record[key]
                else:
                    record[key] = value
                path.write_text(json.dumps(record))
                with self.subTest(record=record), self.assertRaisesRegex(ValueError, "incomplete"):
                    gate.read_reports(root, row, self.origin)

    def test_documentation_receipt_binds_discovery_and_finished_identities(self):
        member = "quality/docs-tests.json"
        cases = ["test_examples.Sample.test_a", "test_examples.Sample.test_b"]
        report = dict(suite="documentation", status="passed", scope="full-tool-domain",
                      discovered=2, executed=2, skipped=0, errors=0, failures=0,
                      unexpected_successes=0, expected_failures=0, case_ids=cases)
        with mock.patch("tools.testing.run_tool_tests.discover_cases", create=True,
                        return_value={"tools/documentation/test_examples.py": cases}):
            gate.validate.check_suite(member, report)
            for ids in ([], cases[:1] * 2, [*cases[:1], "extra"], [*cases, "extra"]):
                with self.subTest(ids=ids), self.assertRaisesRegex(ValueError, "incomplete"):
                    gate.validate.check_suite(member, dict(report, case_ids=ids))

    def test_native_case_counts_are_counts_not_flags(self):
        from hashlib import sha256

        from scripts.ci.test_native_contracts import NativeExecutionTests

        origin = self.origin
        row = dict(id="native-debug", reports=["tdd/execution.json"])
        fixture = NativeExecutionTests("test_all_ctest_and_google_cases_execute_once_with_clean_settings")
        fixture.setUp()
        self.addCleanup(fixture.doCleanups)
        result, diagnostic = fixture.execute()
        self.assertEqual(result, 0, diagnostic)
        path = fixture.summary
        ctest = fixture.build / "ctest-results.xml"
        google = fixture.output / "google/first.xml"
        report = json.loads(path.read_text())
        suite = report["suites"][0]
        ordinary, = report["standalone"]
        binaries = {file.name: file for file in [*fixture.binaries, fixture.ordinary]}
        hashes = {name: sha256(binary.read_bytes()).hexdigest() for name, binary in binaries.items()}
        report["build_schedule_sha256"] = "a" * 64
        path.write_text(json.dumps(report))
        schedule = self.enterContext(mock.patch("scripts.ci.native_build.verify_schedule",
                                               return_value="a" * 64))
        self.assertTrue(gate.read_reports(fixture.build, row, origin))
        schedule.assert_called_once_with(row["id"], fixture.build)
        expect = gate.validate.check_native
        for name, binary in binaries.items():
            other = binary.with_suffix(".real")
            binary.rename(other)
            with self.subTest(missing=name), self.assertRaises(ValueError):
                expect(path.parent, row["id"], report)
            binary.symlink_to(other)
            with self.subTest(alias=name), self.assertRaises(ValueError):
                expect(path.parent, row["id"], report)
            binary.unlink()
            binary.write_bytes(b"changed")
            with self.subTest(changed=name), self.assertRaises(ValueError):
                expect(path.parent, row["id"], report)
            other.replace(binary)
        unscheduled = report.copy()
        del unscheduled["build_schedule_sha256"]
        with self.assertRaises(ValueError):
            expect(path.parent, row["id"], unscheduled)
        self.assertIsNone(expect(path.parent, row["id"], unscheduled, require_schedule=False))
        partial = dict(suite, passed=1, tests=1, cases=suite["cases"][:1])
        second = report["suites"][1]
        path.write_text(json.dumps(dict(report, suites=[partial, second], passed=3)))
        with self.assertRaises(ValueError):
            gate.read_reports(fixture.build, row, origin)
        for delta in (dict(passed=True), dict(passed=3), dict(passed=0),
                      dict(executable_sha256={}), dict(executable_sha256=hashes | {"extra": "a" * 64}),
                      dict(suites=[dict(suite, binary="other"), second]),
                      dict(suites=[dict(suite, cases=[suite["cases"][0]] * 2), second]),
                      dict(standalone=[]), dict(standalone=[ordinary, ordinary]),
                      dict(standalone=[dict(ordinary, status="skipped")]),
                      dict(standalone=[dict(ordinary, binary="other")]),
                      dict(standalone=[dict(ordinary, arguments=["missing"])]),
                      dict(ctest={**report["ctest"], "skipped": 1}),
                      dict(ctest={**report["ctest"], "errors": False}),
                      dict(ctest={**report["ctest"], "tests": 3.0}),
                      dict(suites=[{**suite, "failed": 1, "passed": 1}, second])):
            path.write_text(json.dumps({**report, **delta}))
            with self.assertRaises(ValueError):
                gate.read_reports(fixture.build, row, origin)
        path.write_text(json.dumps(report))
        for member in (ctest, google):
            xml = member.read_text()
            member.write_text(xml + " ")
            with self.assertRaises(ValueError):
                gate.read_reports(fixture.build, row, origin)
            member.write_text(xml)

    def test_receipts_bind_actual_transcript_and_command(self):
        from hashlib import sha256

        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            receipt = folder / "receipt.json"
            command = ["git", "init"]
            empty = dict(bytes=0, sha256=sha256(b"").hexdigest())
            for name in ("stdout.txt", "stderr.txt"):
                (folder / name).write_bytes(b"")
            receipt.write_text(json.dumps(dict(
                command=command, stage="source-sdk-consumer", exit_code=0, child_returncode=0,
                started_ns=11, finished_ns=15,
                outcome="completed", withdrawal_complete=True, withdrawal_stable=True,
                withdrawn_processes=[], stdout=empty, stderr=empty)))
            verify = gate.validate.command_receipt
            self.assertEqual(verify(receipt, "source-sdk-consumer"), command)
            for window in ((12, 16), (10, 14), (16, 24)):
                with self.subTest(window=window), self.assertRaises(ValueError):
                    verify(receipt, "source-sdk-consumer", window=window)
            self.assertEqual(verify(receipt, "source-sdk-consumer", window=(10, 16)), command)
            (folder / "stdout.txt").write_text("unexpected")
            with self.assertRaises(ValueError):
                verify(receipt, "source-sdk-consumer")

    def test_sdk_products_bind_image_bytes_to_their_own_build(self):
        from hashlib import sha256

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            image = root / "firmware build/bin/blink.elf"
            image.parent.mkdir(parents=True)
            image.write_bytes(b"binary")
            record = dict(path="/original/firmware build/bin/blink.elf",
                          sha256=sha256(b"binary").hexdigest(), size=6)
            verify = gate.validate.sdk_product
            verify(image, record)
            for invalid in (dict(record, path="/original/second build/bin/blink.elf"),
                            dict(record, sha256="0" * 64), dict(record, size=3)):
                with self.assertRaises(ValueError):
                    verify(image, invalid)
            image.write_bytes(b"other!")
            with self.assertRaises(ValueError):
                verify(image, record)

    def test_sdk_arm_reports_use_the_manifest_artifacts(self):
        resources = dict(sha256="a" * 64, path="fw.resources.json", size=11)
        observed = dict(resources=resources, binary={"path": "fw.bin"}, map={"path": "fw.map"})
        product = {"resources.json": resources, "bin": observed["binary"], "map": observed["map"]}
        verify = gate.validate.sdk_arm_outputs
        verify(product, observed)
        verify({"inputs": {}, "resources": resources}, observed)
        for name in product:
            with self.assertRaises(ValueError):
                verify({**product, name: dict(product[name], sha256="0" * 64)}, observed)

    def test_service_retention_obligation_uses_the_resolved_controllers(self):
        from tools.maintenance.consumer_profiles import SERVICE_CONSUMERS

        spec = next(s for s in SERVICE_CONSUMERS if s.arm and s.scenario == "common_components")
        check = gate.validate.check_service_retention
        check(spec, {"controllers": []}, None)
        for config, record in (({}, None), ({"controllers": [{}]}, None),
                               ({"controllers": [{}]}, {"path": "receipt"}),
                               ({"controllers": []}, {"path": "receipt"})):
            with self.assertRaises(ValueError):
                check(spec, config, record)

    def test_worker_rejects_swapped_or_truncated_domain_reports(self):
        datasets = [
            ("tools", "quality/tools-configure.json", dict(
                status="passed", suite="ci", scope="full-tool-domain", skipped=0,
                discovered=1, executed=1)),
            ("docs", "documentation/documentation-build.json", dict(
                status="passed", languages=["en"], command_receipts=["one"])),
            ("sdk", "quality/sdk-consumers/verification.json", dict(
                status="passed", consumers=[{}], commands=[{}])),
            ("arch", "cache-control/report.json", dict(
                status="passed", scope="cortex_m_primitives_and_atomic_compiler_probe",
                physical_status="not_executed", commands=[{"argv": ["gcc"]}])),
        ]
        with tempfile.TemporaryDirectory() as tmp:
            for name, member, report in datasets:
                path = Path(tmp) / member
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(json.dumps(report))
                with self.subTest(member=member), self.assertRaises(ValueError):
                    gate.read_reports(Path(tmp), dict(id=name, reports=[member]), self.origin)

    def test_exact_fixture_and_exit_set(self):
        row = next(r for r in self.plan["obligations"] if r["id"].startswith("provider-"))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / row["reports"][0]
            path.parent.mkdir(parents=True)
            report = dict(source=self.origin["checkout"], run_id="16", attempt="2",
                          chunk=row["id"], digest=row["assembly"], plan=row["cases"],
                          results=[dict(name=c["name"], status="PASS", exits=[0] * len(c["commands"]))
                                   for c in row["cases"]])
            path.write_text(json.dumps(report))
            with self.assertRaises(ValueError):
                gate.read_reports(root, row, self.origin)
            archive = root / "assembly-evidence.tgz"
            archive.write_bytes(b"archive")
            observed = dict(schema=1, source=self.origin["checkout"], chunk=row["id"],
                            assembly=row["assembly"], images={}, archive=dict(
                                count=1, bytes=archive.stat().st_size, sha256=gate.file_digest(archive)))
            (path.parent / "observed.json").write_text(json.dumps(observed))
            with self.assertRaises(ValueError):
                gate.read_reports(root, row, self.origin)
            for case in row["cases"]:
                command, = case["commands"]
                fixtures = [Path(command[i + 1]) for i, flag in enumerate(command)
                            if flag == "--fixture"]
                for index, fixture in enumerate(fixtures):
                    build = f"{index:03d}-{fixture.parent.name}-{fixture.stem}"
                    prefix = Path(case["directory"]).relative_to("build") / build / "bin"
                    name = (prefix / "example.manifest.json").as_posix()
                    observed["images"][name] = dict(
                        assembly=gate.file_digest(gate.ROOT / fixture),
                        manifest=gate.digest(name), profile="a" * 64,
                        dependencies={"example": ["example_nexus_startup"], "example_nexus_startup": []},
                        contexts={"1" * 64: dict(target="example", inputs=["main.c"]),
                                  "2" * 64: dict(target="example_nexus_startup", inputs=["startup.S"])})
            (path.parent / "observed.json").write_text(json.dumps(observed))
            self.assertTrue(gate.read_reports(root, row, self.origin))
            archive.write_bytes(b"changed")
            with self.assertRaises(ValueError):
                gate.read_reports(root, row, self.origin)
            archive.write_bytes(b"archive")
            for key in ("source", "run_id", "attempt", "chunk", "digest", "plan", "results"):
                path.write_text(json.dumps({**report, key: None}))
                with self.assertRaises(ValueError):
                    gate.read_reports(root, row, self.origin)
            report["results"][0]["exits"][0] = 1
            path.write_text(json.dumps(report))
            with self.assertRaises(ValueError):
                gate.read_reports(root, row, self.origin)


if __name__ == "__main__":
    unittest.main()
