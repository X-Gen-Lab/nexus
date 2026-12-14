"""Version policy is metadata, never a competing configuration authority."""
from tools.configure.tests.native_fixture import native_fixture
import copy
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import shutil
from unittest.mock import patch
import unittest
from tools.maintenance import compatibility
from tools.configure import metadata

ROOT = Path(__file__).resolve().parents[3]

class CompatibilityTests(unittest.TestCase):
    def setUp(self):
        self.policy = json.loads((ROOT / compatibility.POLICY).read_text())
        self.version = self.policy["semantic_version"]
        self.epoch = self.policy["factory_abi_epoch"]
        self.typed_epoch = self.policy["schemas"]["typed_ir"]
        major, minor, patch_version = map(int, self.version.split("."))
        self.other_version = f"{major}.{minor}.{patch_version + 1}"
        self.observed = {"semantic_version": self.version,
                         "schemas": dict(self.policy["schemas"]),
                         "source_sdk_exact_only": True, "factory_abi_epoch": self.epoch}

    def test_power_stage_cycle_contract_requires_epoch_seven(self):
        from tools.configure.generation import factory
        from tools.configure.ir import ConfigurationIR

        self.assertEqual(self.policy["factory_abi_epoch"], 7)
        self.assertEqual(factory.FACTORY_ABI_EPOCH, 7)
        self.assertEqual(ConfigurationIR.source_epoch, self.typed_epoch)

    def test_current_policy_matches_actual_authorities(self):
        report = compatibility.check(ROOT)
        self.assertEqual(report["status"], "consistent")
        self.assertEqual(report["factory_abi_epoch"], self.epoch)
        self.assertFalse(report["binary_abi_supported"])
        self.assertFalse(report["physical_qualification"])
        self.assertGreaterEqual(len(report["inputs"]), 7)

    def test_typed_source_epoch_is_separate_from_json_projection(self):
        from tools.configure import configure
        from tools.configure.ir import ConfigurationIR

        result = configure.resolve_ir(
            ROOT / "tests/support/native/assemblies/native-gpio.toml", test_support=native_fixture(ROOT / "tests/support/native/assemblies/native-gpio.toml"))
        observed = compatibility.observe(ROOT)
        self.assertIsInstance(result, ConfigurationIR)
        self.assertEqual(result.source_epoch, self.typed_epoch)
        self.assertEqual(result.to_dict()["schema_version"], 1)
        self.assertNotIn("source_epoch", result.to_dict())
        self.assertEqual(observed["schemas"]["typed_ir"], self.typed_epoch)
        self.assertEqual(observed["schemas"]["assembly_projection"], 2)

    def test_changed_typed_ir_epoch_is_rejected(self):
        for before, after in (
                (f"source_epoch: ClassVar[int] = {self.typed_epoch}",
                 f"source_epoch: ClassVar[int] = {self.typed_epoch + 1}"),
                (f"source_epoch: ClassVar[int] = {self.typed_epoch}",
                 "source_epoch: ClassVar[int] = True")):
            with self.subTest(after=after), tempfile.TemporaryDirectory() as directory:
                root = self.fixture(directory)
                path = root / "tools/configure/ir.py"
                source = path.read_text()
                self.assertTrue(before in source, "IR epoch declaration missing")
                path.write_text(source.replace(before, after))
                with self.assertRaisesRegex(ValueError, "schema|epoch"):
                    compatibility.check(root)

    def test_changed_emitted_projection_schema_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.fixture(directory)
            path = root / "tools/configure/generation/emission.py"
            source = path.read_text()
            self.assertIn("RESOLVED_SCHEMA_VERSION = 2", source)
            path.write_text(source.replace("RESOLVED_SCHEMA_VERSION = 2",
                                           "RESOLVED_SCHEMA_VERSION = 3"))
            with self.assertRaisesRegex(ValueError, "schema"):
                compatibility.check(root)

    def test_snapshot_policy_checks_actual_supported_factory_epoch(self):
        self.assertIs(metadata.policy_contract(self.policy, expected_factory_epoch=self.epoch), self.policy)
        for epoch in (0, self.epoch - 1, self.epoch + 1, True, str(self.epoch)):
            with self.subTest(epoch=epoch), self.assertRaisesRegex(ValueError, "epoch"):
                metadata.policy_contract(self.policy, expected_factory_epoch=epoch)

    def test_header_lines_come_from_validated_policy(self):
        self.assertEqual(metadata.header_lines(self.policy), [
            f'#define NEXUS_PLATFORM_VERSION "{self.version}"',
            f'#define NEXUS_FACTORY_ABI_EPOCH {self.epoch}U'])
        invalid = copy.deepcopy(self.policy)
        invalid["semantic_version"] = self.version + '"'
        with self.assertRaises(ValueError): metadata.header_lines(invalid)

    def test_supported_factory_code_generation_is_observed(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.fixture(directory)
            path = root / "tools/configure/generation/factory.py"
            path.write_text(path.read_text().replace(f"FACTORY_ABI_EPOCH = {self.epoch}", f"FACTORY_ABI_EPOCH = {self.epoch + 1}"))
            with self.assertRaisesRegex(ValueError, "factory.*epoch"):
                compatibility.check(root)

    def test_all_manufacturer_fact_schemas_are_bound_to_observation(self):
        observed = compatibility.observe(ROOT)
        paths = {item["path"] for item in observed["inputs"]}
        expected = {str(path.absolute())
                    for name in ("soc.json", "routes.json")
                    for path in (ROOT / "soc").rglob(name)}
        self.assertTrue(expected.issubset(paths), sorted(expected - paths))

    def test_invalid_manufacturer_facts_cannot_hide_behind_native(self):
        for family in ("stm32/stm32f4",):
            for name in ("soc.json", "routes.json"):
                with self.subTest(family=family, name=name):
                    with tempfile.TemporaryDirectory() as directory:
                        root = self.fixture(directory)
                        path = root / "soc" / family / name
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_text('{"schema_version":999}')
                        with self.assertRaisesRegex(ValueError,
                                                    "fact schema differs"):
                            compatibility.check(root)

    def test_exact_source_generation_is_accepted(self):
        report = compatibility.validate(self.policy, self.observed, self.epoch)
        self.assertEqual(report["semantic_version"], self.version)

    def test_unknown_requested_epoch_is_rejected(self):
        for epoch in (0, self.epoch - 1, self.epoch + 1, 999, True, str(self.epoch)):
            with self.subTest(epoch=epoch), self.assertRaises(ValueError):
                compatibility.validate(self.policy, self.observed, epoch)

    def test_missing_policy_is_fail_closed(self):
        with tempfile.TemporaryDirectory() as directory, self.assertRaises(ValueError):
            compatibility.load_policy(Path(directory))

    def test_duplicate_json_policy_keys_are_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / compatibility.POLICY
            path.parent.mkdir(); path.write_text('{"schema_version":1,"schema_version":1}')
            with self.assertRaisesRegex(ValueError, "Duplicate"):
                compatibility.load_policy(Path(directory))

    def test_policy_symlink_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / compatibility.POLICY
            path.parent.mkdir(); path.symlink_to(ROOT / compatibility.POLICY)
            with self.assertRaisesRegex(ValueError, "symlink|regular"):
                compatibility.load_policy(Path(directory))

    def test_unknown_or_missing_policy_fields_are_rejected(self):
        for key in ("schema_version", "kind", "semantic_version", "factory_abi_epoch", "source_sdk", "schemas"):
            changed = copy.deepcopy(self.policy); del changed[key]
            with self.subTest(key=key), self.assertRaises(ValueError):
                compatibility.validate(changed, self.observed)
        changed = copy.deepcopy(self.policy); changed["binary_compatible"] = True
        with self.assertRaises(ValueError): compatibility.validate(changed, self.observed)

    def test_source_only_exact_policy_cannot_claim_binary_compatibility(self):
        for key, value in (("delivery", "binary"), ("version_matching", "semver_range"), ("binary_abi", "stable")):
            changed = copy.deepcopy(self.policy); changed["source_sdk"][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                compatibility.validate(changed, self.observed)

    def test_boolean_epoch_or_schema_are_not_integer_versions(self):
        for key in self.policy["schemas"]:
            changed = copy.deepcopy(self.policy); changed["schemas"][key] = True
            with self.subTest(key=key), self.assertRaises(ValueError):
                compatibility.validate(changed, self.observed)
        for key in ("schema_version", "factory_abi_epoch"):
            changed = copy.deepcopy(self.policy); changed[key] = True
            with self.subTest(key=key), self.assertRaises(ValueError):
                compatibility.validate(changed, self.observed)

    def test_actual_project_semantic_version_must_match(self):
        observed = copy.deepcopy(self.observed)
        observed["semantic_version"] = self.other_version
        with self.assertRaisesRegex(ValueError, "version"):
            compatibility.validate(self.policy, observed)

    def test_each_real_schema_epoch_must_match(self):
        for key in self.observed["schemas"]:
            observed = copy.deepcopy(self.observed); observed["schemas"][key] += 1
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "schema"):
                compatibility.validate(self.policy, observed)

    def test_new_schema_requires_explicit_policy_review(self):
        observed = copy.deepcopy(self.observed); observed["schemas"]["new_schema"] = 1
        with self.assertRaisesRegex(ValueError, "schema"):
            compatibility.validate(self.policy, observed)

    def test_real_package_cannot_accept_version_ranges(self):
        observed = copy.deepcopy(self.observed); observed["source_sdk_exact_only"] = False
        with self.assertRaisesRegex(ValueError, "exact"):
            compatibility.validate(self.policy, observed)

    def test_generated_factory_macro_mismatch_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "nexus_factory.h"
            for epoch in (self.epoch - 1, self.epoch + 1):
                with self.subTest(epoch=epoch):
                    header.write_text(f'#define NEXUS_FACTORY_ABI_EPOCH {epoch}U\n'
                                      f'#define NEXUS_PLATFORM_VERSION "{self.version}"\n')
                    with self.assertRaisesRegex(ValueError, "epoch"):
                        compatibility.check(ROOT, generated=header)

    def test_generated_factory_version_mismatch_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "nexus_factory.h"
            header.write_text(f'#define NEXUS_FACTORY_ABI_EPOCH {self.epoch}U\n'
                              f'#define NEXUS_PLATFORM_VERSION "{self.other_version}"\n')
            with self.assertRaisesRegex(ValueError, "version"):
                compatibility.check(ROOT, generated=header)

    def test_generated_factory_matching_macros_are_accepted(self):
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "nexus_factory.h"
            header.write_text(f'#define NEXUS_FACTORY_ABI_EPOCH {self.epoch}U\n'
                              f'#define NEXUS_PLATFORM_VERSION "{self.version}"\n')
            self.assertEqual(compatibility.check(ROOT, generated=header)["status"], "consistent")

    def test_hosted_sdk_observes_its_own_facts_and_assemblies(self):
        with tempfile.TemporaryDirectory() as directory:
            prefix = Path(directory) / "hosted SDK"
            subprocess.run([sys.executable, "-B", ROOT / "cmake/package/package_source_sdk.py",
                            "--source", ROOT, "--output", prefix, "--development-fixture",
                            "--backend", "idf_freertos"], check=True, capture_output=True)
            sdk = prefix / "share/nexus/src"
            report = compatibility.check(ROOT, sdk=sdk)
            paths = {Path(item["path"]) for item in report["inputs"]}
            for path in sdk.glob("boards/*/board.json"):
                self.assertIn(path, paths)
            for path in (sdk / "boards/espressif").glob("*/*"):
                if path.suffix in (".json", ".toml"):
                    self.assertIn(path, paths)
            for path in (sdk / "soc/espressif/facts").glob("*.json"):
                self.assertIn(path, paths)

            for name, content in (
                ("boards/espressif/esp32c3/board.json", None),
                ("soc/espressif/facts/esp32.json", {"target": "esp32s3"}),
                ("boards/espressif/esp32/board.json", {"schema_version": 99}),
                ("boards/espressif/esp32c3/spi.toml", "schema = true"),
            ):
                path = sdk / name
                original = path.read_bytes()
                with self.subTest(name=name):
                    if content is None:
                        path.unlink()
                    elif isinstance(content, dict):
                        path.write_text(json.dumps(dict(json.loads(original), **content)))
                    else:
                        path.write_text(original.decode().replace("schema = 2", content))
                    with self.assertRaises(ValueError):
                        compatibility.observe(sdk, backend="idf_freertos")
                    path.write_bytes(original)

    def test_package_inspection_verifies_real_manifest_not_marker(self):
        with tempfile.TemporaryDirectory() as directory:
            (Path(directory) / ".nexus-source-sdk.json").write_text('{}')
            with self.assertRaises(ValueError): compatibility.check(ROOT, sdk=Path(directory))


    def fixture(self, directory):
        root = Path(directory)
        names = [compatibility.POLICY, "CMakeLists.txt", "tools/configure/authored.py",
                 "tools/configure/configure.py", "tools/configure/runtime.py",
                 "tools/configure/ir.py", "tools/configure/generation/emission.py",
                 "tools/configure/assembly.schema.json", "tools/configure/generation/factory.py", "cmake/package/package_source_sdk.py",
                 "cmake/package/NexusConfigVersion.cmake.in", "tests/support/native/board/board.json",
                 "tests/support/native/soc.json", "tests/support/native/routes.json",
                 "boards/stm32f407_qiming_v31/board.json",
                 "soc/stm32/stm32f4/facts/soc.json", "soc/stm32/stm32f4/facts/routes.json"]
        for name in names:
            target = root / name; target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        return root

    def test_changed_policy_during_observation_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.fixture(directory)
            observed = compatibility.observe(root)
            def changing_reader(_root):
                policy = copy.deepcopy(self.policy); policy["factory_abi_epoch"] = 3
                (root / compatibility.POLICY).write_text(json.dumps(policy))
                return observed
            with patch.object(compatibility, "observe", side_effect=changing_reader):
                with self.assertRaisesRegex(ValueError, "changed"):
                    compatibility.check(root)

    def test_actual_schema_change_is_detected_without_mocking_resolver(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self.fixture(directory)
            path = root / "tools/configure/configure.py"
            path.write_text(path.read_text().replace('integer(board["schema_version"], 1, 1, "Board schema")',
                                                    'integer(board["schema_version"], 2, 2, "Board schema")'))
            board = root / "tests/support/native/board/board.json"
            data = json.loads(board.read_text()); data["schema_version"] = 2
            board.write_text(json.dumps(data))
            with self.assertRaisesRegex(ValueError, "schema"):
                compatibility.check(root)

    def test_actual_package_template_cannot_widen_equal_version_ranges(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "version.cmake.in"
            source = (ROOT / "cmake/package/NexusConfigVersion.cmake.in").read_text()
            changed, count = re.subn(
                r'\bNOT\s+PACKAGE_FIND_VERSION_RANGE\s+AND\s+', '', source)
            self.assertEqual(count, 1, "Expected one version-range guard mutation")
            path.write_text(changed)
            with self.assertRaisesRegex(ValueError, "exact"):
                compatibility.package_exact(path, self.version)

    def test_zero_semantic_version_still_uses_distinct_negative_probe(self):
        self.assertTrue(compatibility.package_exact(
            ROOT / "cmake/package/NexusConfigVersion.cmake.in", "0.0.0"))

if __name__ == "__main__": unittest.main()
