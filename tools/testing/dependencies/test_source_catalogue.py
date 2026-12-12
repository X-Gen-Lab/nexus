"""Source provenance, approved transport and recursive scope stay distinct."""
import ast
from dataclasses import FrozenInstanceError, replace
import hashlib
import json
from pathlib import Path
import unittest
from unittest.mock import patch

from tools.maintenance import source_catalogue as catalogue
from tools.maintenance.source_selection import runtime_selection
from tools.maintenance import component_lock

ROOT = Path(__file__).resolve().parents[3]


class SourceCatalogueTests(unittest.TestCase):
    def test_catalogue_does_not_depend_on_configuration_or_preparation(self):
        # Include local imports. Native selection once closed a cycle through
        # the descriptor that resolves catalogue identifiers to approved paths.
        tree = ast.parse(Path(catalogue.__file__).read_text(encoding="utf-8"))
        imports = []
        for node in ast.walk(tree):
            if isinstance(node, ast.Import):
                imports.extend(alias.name for alias in node.names)
            elif isinstance(node, ast.ImportFrom):
                self.assertEqual(node.level, 0, "Catalogue must also load standalone")
                imports.append(node.module or "")
        self.assertFalse([name for name in imports if name.split(".")[0] == "tools"])

    def test_lock_members_receive_full_sdk_proof_from_the_cli(self):
        # No default verifier may silently skip package admission.
        for name in ("cmsis_device", "coremqtt", "lwip", "mbedtls", "mcuboot",
                     "st_usb", "threadx", "stm32f1_hal", "stm32f4_hal"):
            with self.subTest(name=name):
                path = ROOT / "tools/maintenance" / (name + "_lock.py")
                tree = ast.parse(path.read_text(encoding="utf-8"))
                main = next(node for node in tree.body
                            if isinstance(node, ast.FunctionDef) and node.name == "main")
                required = {arg.arg for arg, default in zip(
                    main.args.kwonlyargs, main.args.kw_defaults) if default is None}
                self.assertIn("verify_sdk", required)

    def test_sdk_verifier_tracks_source_selection_without_adding_it_to_board_inputs(self):
        from tools.configure.dependencies import source_names
        selector = "tools/maintenance/source_selection.py"
        self.assertIn(selector, source_names("platform", "stm32f4", sdk=True))
        self.assertNotIn(selector, source_names("platform", "stm32f4"))

    def test_profile_association_does_not_change_a_supplier_lock_contract(self):
        for identifier in ("mcuboot", "mbedtls", "lwip"):
            with self.subTest(identifier=identifier):
                item = catalogue.dependency(identifier)
                self.assertTrue(item.component_profiles)
                self.assertFalse(item.component_source)
                self.assertNotIn(identifier, component_lock.IDENTIFIERS)
        self.assertTrue(catalogue.dependency("cmsis_dsp").component_source)

    def test_component_profiles_select_all_declared_sources(self):
        original = catalogue.dependency("cmsis_dsp")
        changed = replace(original, component_profiles=("cmsis-dsp", "rtt"))
        entries = tuple(changed if item == original else item
                        for item in catalogue.ALL_SOURCE_DEPENDENCIES)
        with patch.object(catalogue, "ALL_SOURCE_DEPENDENCIES", entries):
            selected = runtime_selection(
                "native", backend="native", components=("rtt",),
                test_support=True)
        self.assertTrue({"segger_rtt", "cmsis_dsp"}.issubset(
            {item.identifier for item in selected}))

    def test_component_profiles_require_an_explicit_runtime_source_lock(self):
        original = catalogue.dependency("cmsis_dsp")
        for changes in ({"component_profiles": ["cmsis-dsp"]},
                        {"component_profiles": ("bad_profile",)},
                        {"source_lock": None}, {"scope": "inventory"}):
            with self.subTest(changes=changes):
                invalid = replace(original, **changes)
                with self.assertRaisesRegex(ValueError, "Component profile"):
                    catalogue.validate_catalogue(tuple(
                        invalid if item == original else item
                        for item in catalogue.ALL_DEPENDENCIES))

    def test_selected_sources_keep_their_reviewed_origin_and_license(self):
        # Admission remains in the selected dependency's verifier. The catalogue
        # must connect that lock and its notice without a second report engine.
        selected = (*catalogue.SOURCE_DEPENDENCIES,
                    *catalogue.HOST_TEST_DEPENDENCIES)
        for item in selected:
            with self.subTest(dependency=item.identifier):
                notice = ROOT / item.path / item.notice
                self.assertTrue(notice.is_file())
                self.assertFalse(notice.is_symlink())
                self.assertTrue(notice.read_bytes())
                if item.source_lock is None:
                    continue
                lock = json.loads((ROOT / item.source_lock).read_text())
                record = lock.get('repositories', {}).get(
                    item.alias_of or item.identifier, lock)
                self.assertRegex(record['commit'], r'^[0-9a-f]{40}$')
                for key in ('repository', 'upstream_url', 'url'):
                    if key in record:
                        self.assertEqual(record[key], item.upstream_url)
                if 'fetch_url' in record:
                    self.assertEqual(record['fetch_url'], item.fetch_url)
                license = record['license']
                if isinstance(license, dict):
                    self.assertEqual(license['path'], item.notice)
                    self.assertTrue(license['expression'])
                else:
                    self.assertIsInstance(license, str)
                    self.assertTrue(license)
                expected = record.get('files', {}).get(item.notice)
                if expected is None and isinstance(license, dict):
                    expected = license
                if expected is not None:
                    sha256 = (expected['sha256']
                              if isinstance(expected, dict) else expected)
                    self.assertEqual(hashlib.sha256(notice.read_bytes()).hexdigest(),
                                     sha256)


    def test_runtime_scope_excludes_google_and_keeps_nested_sources_explicit(self):
        self.assertEqual({item.identifier for item in catalogue.SOURCE_DEPENDENCIES}, {
            "freertos", "cmsis_core", "stm32f4_cmsis", "stm32f4_hal",
            "stm32f1_cmsis", "stm32f1_hal",
            "threadx", "lwip", "mbedtls", "coremqtt", "mcuboot",
            "stm32_usb_host", "stm32_usb_device", "flashdb", "littlefs",
            "fatfs", "sfud", "segger_rtt", "letter_shell", "cm_backtrace",
            "cmsis_dsp", "cmsis_nn", "lsm6dsox", "lvgl", "canopen",
            "ov2640", "stm32_bsp_common", "cryptoauthlib"})
        self.assertEqual({item.identifier for item in catalogue.HOST_TEST_DEPENDENCIES},
                         {"googletest"})
        self.assertEqual(catalogue.dependency("googletest").scope, "host-test")
        self.assertTrue(all(item.parent is None
                            for item in catalogue.SOURCE_DEPENDENCIES))
        with self.assertRaises(FrozenInstanceError):
            catalogue.dependency("freertos").fetch_url = "changed"

    def test_upstream_provenance_does_not_change_with_approved_transport(self):
        original = catalogue.dependency("googletest")
        changed = replace(original,
            fetch_url="https://github.com/Reviewed-Test/googletest.git")
        entries = tuple(changed if item == original else item
                        for item in catalogue.ALL_DEPENDENCIES)
        with patch.object(catalogue, "ALL_DEPENDENCIES", entries):
            self.assertEqual(catalogue.dependency(original.path), changed)
            self.assertEqual(catalogue.upstream_dependency(original.upstream_url),
                             changed)
            official = (ROOT / ".gitmodules").read_bytes()
            for item in catalogue.ALL_SOURCE_DEPENDENCIES:
                official = official.replace(item.fetch_url.encode(),
                                            item.upstream_url.encode())
            controlled = official
            for item in catalogue.children():
                controlled = controlled.replace(item.upstream_url.encode(),
                                                item.fetch_url.encode())
            with self.assertRaises(ValueError):
                catalogue.declared_modules(official)
            catalogue.declared_modules(official, upstream=True)
            catalogue.declared_modules(controlled)
            with self.assertRaises(ValueError):
                catalogue.declared_modules(controlled, upstream=True)
        self.assertEqual(changed.upstream_url, original.upstream_url)
        self.assertFalse(hasattr(changed, "origin"))

    def test_real_root_and_nested_declarations_match_exact_catalogue(self):
        root = catalogue.declared_modules((ROOT / ".gitmodules").read_bytes())
        self.assertEqual(len(root), len(catalogue.ALL_SOURCE_DEPENDENCIES))
        nested = catalogue.declared_modules(
            (ROOT / "ext/freertos/.gitmodules").read_bytes(), "ext/freertos")
        self.assertEqual(set(nested), {
            "portable/ThirdParty/Partner-Supported-Ports",
            "portable/ThirdParty/Community-Supported-Ports"})
        for item in catalogue.children("ext/freertos"):
            self.assertNotEqual(catalogue.module_name(item),
                                catalogue.relative_path(item))
            self.assertEqual(nested[catalogue.relative_path(item)], item.fetch_url)

    def test_lwip_is_an_organization_hosted_optional_runtime_source(self):
        item = catalogue.dependency("lwip")
        self.assertEqual(item.path, "ext/lwip")
        self.assertEqual(item.scope, "runtime")
        self.assertEqual(item.upstream_url,
                         "https://github.com/lwip-tcpip/lwip.git")
        self.assertEqual(item.fetch_url,
                         "https://github.com/X-Gen-Lab/lwip.git")
        self.assertEqual(item.notice, "COPYING")
        self.assertEqual(item.source_lock, "dependencies/lwip.lock.json")
        dependencies = runtime_selection(
            "stm32f1", backend="baremetal", components=("network-ipv4",), root=ROOT)
        self.assertIn(item, dependencies)
        modules = catalogue.declared_modules((ROOT / ".gitmodules").read_bytes())
        self.assertEqual(modules[item.path], item.fetch_url)

    def test_mcuboot_has_exact_optional_runtime_provenance_and_lock(self):
        item = catalogue.dependency("mcuboot")
        self.assertEqual(item.path, "ext/mcuboot")
        self.assertEqual(item.scope, "runtime")
        self.assertIsNone(item.parent)
        self.assertEqual(item.upstream_url,
                         "https://github.com/mcu-tools/mcuboot.git")
        self.assertEqual(item.fetch_url,
                         "https://github.com/X-Gen-Lab/mcuboot.git")
        self.assertEqual(item.notice, "LICENSE")
        self.assertEqual(item.source_lock, "dependencies/mcuboot.lock.json")
        modules = catalogue.declared_modules((ROOT / ".gitmodules").read_bytes())
        self.assertEqual(modules[item.path], item.fetch_url)

    def test_nested_name_path_and_fetch_url_are_not_interchangeable(self):
        data = (ROOT / "ext/freertos/.gitmodules").read_bytes()
        for changed in (
                data.replace(b'ThirdParty/FreeRTOS-Kernel-Partner',
                             b'portable/ThirdParty/Partner'),
                data.replace(b'path = portable/', b'path = ../'),
                data.replace(b'https://github.com/', b'https://foreign.invalid/'),
                data + b'\tbranch = main\n'):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                catalogue.declared_modules(changed, "ext/freertos")

    def test_unknown_parent_and_unknown_dependency_reject(self):
        for name in ("missing", "ext/../freertos"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                catalogue.dependency(name)
            with self.subTest(name=name), self.assertRaises(ValueError):
                catalogue.declared_modules(b"", name)

    def test_duplicate_identity_path_or_upstream_reject(self):
        entries = catalogue.ALL_DEPENDENCIES
        for item in (entries[0], replace(entries[0], identifier="other"),
                     replace(entries[0], path="ext/other")):
            with self.subTest(item=item), self.assertRaises(ValueError):
                catalogue.validate_catalogue((*entries, item))

    def test_parent_escape_cycle_and_host_scope_drift_reject(self):
        child = catalogue.children("ext/freertos")[0]
        for changed in (replace(child, parent="ext/missing"),
                        replace(child, parent=child.path),
                        replace(child, path="outside/child"),
                        replace(child, scope="host-test")):
            entries = tuple(changed if item == child else item
                            for item in catalogue.ALL_DEPENDENCIES)
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                catalogue.validate_catalogue(entries)

    def test_source_paths_and_transport_must_be_safe_exact_values(self):
        first, *rest = catalogue.ALL_DEPENDENCIES
        for changed in (replace(first, path="../external"),
                        replace(first, fetch_url="https://user@github.com/a/b.git"),
                        replace(first, fetch_url="https://github.com/a/b.git?x=1"),
                        replace(first, notice="../LICENSE"),
                        replace(first, scope="all")):
            with self.subTest(changed=changed), self.assertRaises(ValueError):
                catalogue.validate_catalogue((changed, *rest))

    def test_generator_input_has_the_same_validated_parent_graph(self):
        self.assertEqual(catalogue.validate_catalogue(
            item for item in catalogue.ALL_DEPENDENCIES),
            catalogue.ALL_DEPENDENCIES)


if __name__ == "__main__":
    unittest.main()
