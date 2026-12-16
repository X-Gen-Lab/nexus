"""The platform pass graph consumes a private snapshot and publishes sealed decisions."""
from dataclasses import FrozenInstanceError
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.configure import configure, dependencies, packages

ROOT = configure.ROOT
GPIO = ROOT / "tools/configure/assemblies/qiming-baremetal-gpio.toml"
SDRAM = ROOT / "tests/integration/assemblies/stm32f4_sdram/f479ni-sdram.toml"
LEAF = "tools/configure/policies/sdram.py"


class PipelineTests(unittest.TestCase):
    def test_fixture_batch_reuses_only_exact_part_facts(self):
        same_part = ROOT / "boards/stm32f407zg_qiming_core/assemblies/minimal.toml"
        other = GPIO.with_name("sky-baremetal-empty.toml")
        with dependencies.observe_domains() as expected_domains:
            expected = configure.resolve_ir(GPIO)
        fixtures = configure.resolve_fixtures([same_part, GPIO, other], ROOT)
        with patch.object(configure, "resolve_device_facts",
                          wraps=configure.resolve_device_facts) as parts, \
                patch.object(configure, "_resolve_source_dependencies",
                             wraps=configure._resolve_source_dependencies) as sources:
            _, first = next(fixtures)
            with dependencies.observe_domains() as observed:
                path, second = next(fixtures)
            self.assertEqual(path, GPIO)
            self.assertEqual(parts.call_count, 1)
            self.assertEqual(sources.call_count, 2)
            self.assertEqual(observed, expected_domains)
            self.assertEqual(second.to_dict(), expected.to_dict())
            self.assertEqual(first.part, second.part)
            self.assertNotEqual(first.board, second.board)
            self.assertNotEqual(first.configuration_sha256, second.configuration_sha256)
            _, third = next(fixtures)
            self.assertNotEqual(third.part, second.part)
            self.assertEqual(parts.call_count, 2)
            self.assertEqual(sources.call_count, 3)

    def test_fixture_batch_rejects_changed_facts_and_new_failures(self):
        fixtures = configure.resolve_fixtures([GPIO, GPIO], ROOT)
        _, first = next(fixtures)
        routes = first.provider_context.package.fact("routes")
        read = Path.read_bytes

        def changed(path):
            return read(path) + (b" " if path == routes else b"")

        with patch.object(Path, "read_bytes", changed), \
                self.assertRaisesRegex(ValueError, "changed"):
            next(fixtures)
        with tempfile.TemporaryDirectory() as directory:
            bad = Path(directory) / "bad.toml"
            bad.write_text(GPIO.read_text().replace('binding = "led0"', 'binding = "missing"'))
            fixtures = configure.resolve_fixtures([GPIO, bad], ROOT)
            next(fixtures)
            with self.assertRaisesRegex(ValueError, "Unknown Board binding: missing"):
                next(fixtures)

    def test_prepared_policy_rechecks_source_even_under_an_existing_observer(self):
        from tools.configure.policies import adc_group
        with dependencies.observe_domains() as observed:
            dependencies.use_policy(adc_group)
            versions = dependencies.policy_versions(observed)
            source = ROOT / "tools/configure/policies/adc_group.py"
            read = Path.read_bytes
            with patch.object(Path, "read_bytes",
                              lambda path: b"changed" if path == source else read(path)):
                with self.assertRaisesRegex(ValueError, "differs from source"):
                    dependencies.recheck_policies(versions)

    def test_resolution_decodes_selected_facts_once_per_call(self):
        facts = ROOT / "soc/stm32/stm32f4/facts"
        watched = {path.read_bytes(): path.name for path in
                   (facts.parent / "package.json", facts / "soc.json", facts / "bindings.json",
                    facts / "routes.json", facts / "controllers.json", facts / "clocks.json",
                    facts / "devices.json")}
        seen = []
        loads = json.loads

        def count(data, *args, **kwargs):
            raw = data.encode() if isinstance(data, str) else data
            if raw in watched:
                seen.append(watched[raw])
            return loads(data, *args, **kwargs)

        with patch.object(json, "loads", count):
            for _ in range(2):
                seen.clear()
                configure.resolve_ir(GPIO)
                self.assertCountEqual(seen, watched.values())
            seen.clear()
            with tempfile.TemporaryDirectory() as directory:
                configure.configure(GPIO, Path(directory) / "bundle")
            self.assertCountEqual(seen, watched.values())

    def test_package_reader_checks_fresh_bytes_without_redecoding(self):
        path = ROOT / "soc/stm32/stm32f4/facts/soc.json"
        reader = packages.FactReader()
        with patch.object(json, "loads", wraps=json.loads) as loads:
            original = reader(path)
            original["cpu"]["arch"] = "mutated"
            self.assertNotEqual(reader(path)["cpu"]["arch"], "mutated")
            self.assertEqual(loads.call_count, 1)

    def test_mutable_views_do_not_edit_the_snapshot_or_hide_replaced_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fact.json"
            path.write_bytes(b'{"values":[1]}')
            stamp = path.stat().st_mtime_ns
            read = configure._SnapshotReader({})
            read(path)["values"].append(2)
            self.assertEqual(read(path), {"values": [1]})
            path.write_bytes(b'{"values":[3]}')
            os.utime(path, ns=(stamp, stamp))
            with self.assertRaisesRegex(ValueError, "changed"):
                read(path)
            self.assertEqual(configure._SnapshotReader({})(path), {"values": [3]})

    def test_frozen_decisions_reach_the_ir_without_reselecting(self):
        admit = configure.pipeline.admit_target
        components = configure.pipeline.admit_components
        with patch.object(configure.pipeline, "admit_target", wraps=admit) as target, \
                patch.object(configure.pipeline, "admit_components", wraps=components) as selected:
            result = configure.resolve_ir(GPIO)
        target.assert_called_once()
        selected.assert_called_once()
        _, intent, _, execution, memory, graph = target.call_args.args
        self.assertIs(selected.call_args.args[-1], graph)
        # Integration attaches bindings while retaining the validated graph.
        for actual, declared in zip(result.controllers, graph.controllers, strict=True):
            self.assertEqual(actual.id, declared.id)
            self.assertIs(actual.options, declared.options)
            self.assertIsNotNone(actual.integration)
        self.assertIs(result.resource_plan, graph.resources)
        self.assertIs(result.cpu_profile, execution.cpu)
        self.assertIs(result.memory_budget, memory.budget)
        self.assertEqual(result.components, tuple(selected.call_args.args[0]))
        with self.assertRaises(FrozenInstanceError):
            graph.controllers = ()
        with self.assertRaises(TypeError):
            result.inputs[0]["sha256"] = "invalid"
        with self.assertRaises(TypeError):
            intent.assembly.memory_budgets["main_stack_bytes"] = 0

    def test_unselected_sdram_code_is_not_imported_by_gpio(self):
        script = (
            "from tools.configure import configure\n"
            "import sys\n"
            "configure.resolve_ir(configure.ROOT / sys.argv[1])\n"
            "print('tools.configure.policies.sdram' in sys.modules)\n")
        for source, expected in ((GPIO, "False"), (SDRAM, "True")):
            with self.subTest(source=source):
                process = subprocess.run(
                    [sys.executable, "-B", "-c", script, str(source)],
                    capture_output=True, text=True, cwd=ROOT, timeout=30)
                self.assertEqual(process.returncode, 0, process.stderr)
                self.assertEqual(process.stdout.strip(), expected)

    def test_nested_and_warm_passes_retain_only_consumed_rules(self):
        with dependencies.observe_domains() as outer:
            with dependencies.observe_domains() as inner:
                configure.resolve_ir(SDRAM)
            self.assertIn("policies/sdram", inner)
            with dependencies.observe_domains() as sibling:
                configure.resolve_ir(GPIO)
            self.assertNotIn("policies/sdram", sibling)
        self.assertIn("policies/sdram", outer)
        with dependencies.observe_domains() as warm:
            configure.resolve_ir(SDRAM)
        self.assertEqual(inner, warm)
        self.assertIn(LEAF, dependencies.source_names("platform", None))

    def test_failed_observation_does_not_leak_and_unknown_scope_keeps_all(self):
        def cancel_resolution():
            with dependencies.observe_domains() as failed:
                configure.resolve_ir(SDRAM)
                self.assertIn("policies/sdram", failed)
                raise ValueError("cancel")

        self.assertRaisesRegex(ValueError, "cancel", cancel_resolution)
        with dependencies.observe_domains() as selected:
            configure.resolve_ir(GPIO)
        self.assertNotIn("policies/sdram", selected)
        full = dependencies.source_names("platform", None)
        self.assertEqual(dependencies.source_names("platform", None, domains={"unknown"}), full)

    def test_installed_and_source_snapshots_agree_with_replayed_domain_scope(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "generated"
            for source in (SDRAM, GPIO, SDRAM):
                configure.configure(source, output)
                code = configure.load(output / "configuration_code_paths.json")
                with dependencies.observe_domains() as used:
                    result = configure.resolve_ir(source)
                for installed in (False, True):
                    replay, _ = dependencies.snapshot(
                        mode="platform", family=result.soc_family, sdk=installed,
                        backend=result.backend, source_dependencies=result.source_dependencies,
                        domains=used)
                    self.assertEqual(LEAF in replay, source == SDRAM)
                    if not installed:
                        self.assertEqual(code, replay)
