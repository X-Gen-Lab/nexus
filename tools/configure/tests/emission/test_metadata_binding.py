"""Generated identities bind the canonical source-interface metadata bytes."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import tempfile
import unittest
from unittest.mock import patch

from tools.configure import configure as gate, metadata, runtime


class MetadataBindingTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for name in (metadata.POLICY, "components/catalog.json",
                     "tests/support/native/soc.json", "tests/support/native/routes.json",
                     "tests/support/native/board/board.json"):
            target = self.root / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(gate.ROOT / name, target)
        self.policy_path = self.root / metadata.POLICY
        self.policy = json.loads(self.policy_path.read_text())
        self.version = self.policy["semantic_version"]
        self.epoch = self.policy["factory_abi_epoch"]
        major, minor, patch_version = map(int, self.version.split("."))
        self.other_version = f"{major}.{minor}.{patch_version + 1}"
        self.assembly = self.root / "assembly.toml"
        self.assembly.write_text('schema=2\nboard="native_reference"\n'
                                 'backend="native"\nclock="model"\n'
                                 '[memory]\nmain_stack_bytes=2048\n')
        facts = json.loads((self.root / "tests/support/native/soc.json").read_text())
        self.cpu_facts = self.root / "cpu.json"
        self.cpu_facts.write_text(json.dumps({"schema_version": 1,
            "cpu": facts["cpu"], "irq": facts["irq"], "clock_hz": 1000000}))
        self.runtime = self.root / "runtime.toml"
        self.runtime.write_text('schema_version=1\ncpu_facts="cpu.json"\n'
                                'backend="baremetal"\noptimization="Os"\n')

    def change_policy(self, **changes):
        value = json.loads(self.policy_path.read_text())
        value.update(changes)
        self.policy_path.write_text(json.dumps(value))

    def test_regular_file_admission_observes_the_leaf_once_without_following(self):
        path = self.policy_path
        with patch("os.stat", wraps=os.stat) as follow, \
                patch("os.lstat", wraps=os.lstat) as direct:
            self.assertEqual(metadata.regular(path), path)
        calls = [call for call in follow.call_args_list if Path(call.args[0]) == path]
        self.assertFalse(any(call.kwargs.get("follow_symlinks", True) for call in calls))
        observations = len(calls) + sum(
            Path(call.args[0]) == path for call in direct.call_args_list)
        self.assertEqual(observations, 1)

    def test_regular_file_rechecks_every_parent_before_normalization(self):
        parent = self.policy_path.parent
        alias = self.root / "alias"
        alias.symlink_to(parent, target_is_directory=True)
        cycle = self.root / "cycle"
        cycle.symlink_to(cycle, target_is_directory=True)
        metadata.regular(self.policy_path)
        for path in (alias / ".." / metadata.POLICY, alias / self.policy_path.name,
                     parent, parent / "missing.json", cycle / "file"):
            with self.subTest(path=path), self.assertRaises(ValueError):
                metadata.regular(path)

    def test_owner_observer_is_an_explicit_optional_component(self):
        self.assembly.write_text(self.assembly.read_text().replace(
            '[memory]', 'components=["owner-observer"]\n[memory]'))
        result = gate.resolve_ir(self.assembly, self.root, test_support=True)
        self.assertEqual(result.components, ("owner-observer",))

    def test_assembly_header_and_input_closure_bind_policy(self):
        output = self.root / "platform"
        result = gate.configure(self.assembly, output, self.root, test_support=True)
        identity = next(record for record in result["inputs"]
                        if record["path"] == metadata.POLICY)
        self.assertEqual(identity["sha256"], hashlib.sha256(
            self.policy_path.read_bytes()).hexdigest())
        header = (output / "nexus_config.h").read_text()
        self.assertIn(f'#define NEXUS_PLATFORM_VERSION "{self.version}"', header)
        self.assertIn(f'#define NEXUS_FACTORY_ABI_EPOCH {self.epoch}U', header)
        self.assertEqual(metadata.FACTORY_ABI_EPOCH, self.epoch)

    def test_assembly_policy_change_invalidates_configuration_identity(self):
        before = gate.resolve_ir(self.assembly, self.root, test_support=True).configuration_sha256
        self.change_policy(semantic_version=self.other_version)
        result = gate.configure(self.assembly, self.root / "changed", self.root, test_support=True)
        self.assertNotEqual(before, result["configuration_sha256"])
        self.assertIn(f'#define NEXUS_PLATFORM_VERSION "{self.other_version}"',
                      (self.root / "changed/nexus_config.h").read_text())

    def test_unsupported_factory_epoch_rejects_owned_assembly_bundle(self):
        output = self.root / "platform"
        for epoch in (self.epoch - 1, self.epoch + 1):
            with self.subTest(epoch=epoch):
                self.change_policy(factory_abi_epoch=self.epoch)
                gate.configure(self.assembly, output, self.root, test_support=True)
                self.change_policy(factory_abi_epoch=epoch)
                with self.assertRaisesRegex(ValueError, "factory epoch"):
                    gate.configure(self.assembly, output, self.root, test_support=True)
                self.assertFalse(output.exists())

    def test_owned_output_marker_cannot_authorize_policy_input_deletion(self):
        directory = self.policy_path.parent
        original = self.policy_path.read_bytes()
        (directory / ".nexus-config-bundle").write_text("old bundle")
        with self.assertRaises(ValueError):
            gate.configure(self.assembly, directory, self.root, test_support=True)
        self.assertTrue(self.policy_path.is_file())
        self.assertEqual(self.policy_path.read_bytes(), original)

    def test_runtime_uses_same_policy_snapshot_and_version_macros(self):
        output = self.root / "runtime-output"
        with patch.object(runtime, "ROOT", self.root, create=True):
            before = runtime.configure(self.runtime, output)
            self.assertEqual(before.inputs["platform_metadata"], str(self.policy_path))
            self.assertIn(str(self.policy_path), before.snapshots)
            header = (output / "nexus_config.h").read_text()
            self.assertIn(f'#define NEXUS_PLATFORM_VERSION "{self.version}"', header)
            self.assertIn(f'#define NEXUS_FACTORY_ABI_EPOCH {self.epoch}U', header)
            self.change_policy(semantic_version=self.other_version)
            after = runtime.configure(self.runtime, output)
            self.assertNotEqual(before.input_sha256, after.input_sha256)
            self.assertNotEqual(before.configuration_sha256,
                                after.configuration_sha256)

    def test_runtime_epoch_mismatch_invalidates_owned_bundle(self):
        output = self.root / "runtime-output"
        with patch.object(runtime, "ROOT", self.root, create=True):
            for epoch in (self.epoch - 1, self.epoch + 1):
                with self.subTest(epoch=epoch):
                    self.change_policy(factory_abi_epoch=self.epoch)
                    runtime.configure(self.runtime, output)
                    self.change_policy(factory_abi_epoch=epoch)
                    with self.assertRaisesRegex(ValueError, "factory epoch"):
                        runtime.configure(self.runtime, output)
                    self.assertFalse(output.exists())

    def test_assembly_policy_change_during_emission_is_rejected(self):
        output = self.root / "platform"
        original = gate.generate

        def changing(result, directory):
            original(result, directory)
            self.change_policy(semantic_version=self.other_version)

        with patch.object(gate, "generate", changing):
            with self.assertRaisesRegex(ValueError, "changed"):
                gate.configure(self.assembly, output, self.root, test_support=True)
        self.assertFalse(output.exists())

    def test_runtime_policy_change_during_emission_is_rejected(self):
        output = self.root / "runtime-output"
        original = runtime._emit

        def changing(*args, **kwargs):
            result = original(*args, **kwargs)
            self.change_policy(semantic_version=self.other_version)
            return result

        with patch.object(runtime, "ROOT", self.root, create=True):
            with patch.object(runtime, "_emit", changing):
                with self.assertRaisesRegex(ValueError, "changed"):
                    runtime.configure(self.runtime, output)
        self.assertFalse(output.exists())

    def test_runtime_cli_emits_and_binds_policy(self):
        output = self.root / "cpu-output"
        args = ['--assembly', str(self.runtime),
                '--output', str(output)]
        with patch.object(runtime, "ROOT", self.root):
            self.assertEqual(runtime.main(args), 0)
            before = json.loads((output / "resolved-cpu.json").read_text())
            self.assertIn(f'#define NEXUS_FACTORY_ABI_EPOCH {self.epoch}U',
                          (output / "nexus_config.h").read_text())
            self.change_policy(semantic_version=self.other_version)
            self.assertEqual(runtime.main(args), 0)
            after = json.loads((output / "resolved-cpu.json").read_text())
            self.assertNotEqual(before['input_sha256'], after['input_sha256'])


if __name__ == '__main__':
    unittest.main()
