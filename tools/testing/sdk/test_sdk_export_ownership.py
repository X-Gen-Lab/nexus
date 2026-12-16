"""SDK exports follow package ownership rather than per-driver source lists."""
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]


def packager():
    spec = importlib.util.spec_from_file_location(
        "sdk_export_ownership", ROOT / "cmake/package/package_source_sdk.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class SDKExportOwnershipTests(unittest.TestCase):
    def setUp(self):
        self.sdk = packager()
        self.temporary = tempfile.TemporaryDirectory(prefix="SDK package owner ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.package = self.root / "soc/acme/reviewed"
        self.package.mkdir(parents=True)
        for name in ("soc.json", "routes.json", "CMakeLists.txt"):
            (self.package / name).write_text("{}\n")
        (self.package / "package.json").write_text(json.dumps({
            "schema_version": 1, "interface_version": 2,
            "id": "reviewed", "family": "reviewed", "vendor": "acme",
            "source_directory": ".",
            "facts": {"soc": "soc.json", "routes": "routes.json"},
            "dependencies": {},
            "cmake": {"entry": "CMakeLists.txt", "target": "reviewed_soc"},
            "exports": {"roots": ["."], "exclude": ["testing"]}}))

    def default_scope(self):
        path = self.root / "dependencies/platform-compatibility.json"
        path.parent.mkdir(parents=True, exist_ok=True)
        value = json.loads((ROOT / "dependencies/platform-compatibility.json").read_text())
        value["source_sdk"]["default_package_manifests"] = [
            "soc/acme/reviewed/package.json"]
        path.write_text(json.dumps(value))

    def second_package(self):
        second = self.root / "soc/acme/unselected"
        second.mkdir(parents=True)
        value = json.loads((self.package / "package.json").read_text())
        value.update(id="unselected", family="unselected")
        value["dependencies"] = {"hal": "stm32f4_hal"}
        for name in ("soc.json", "routes.json", "CMakeLists.txt"):
            (second / name).write_text("{}\n")
        (second / "package.json").write_text(json.dumps(value))
        return second

    def test_shared_cmake_integration_survives_snapshot_selection(self):
        self.default_scope()
        name = "integrations/Power.cmake"
        module = self.root / name
        module.parent.mkdir()
        module.write_text("include_guard(GLOBAL)\n")
        self.committed_package()
        entries = self.sdk.tree_entries(self.root)
        self.assertIn(name, self.sdk.snapshot_files(self.root, entries))
        self.assertIn(name, self.sdk._required_source_members(self.root))

    def test_default_profile_is_owned_by_input_root_and_does_not_expand(self):
        self.default_scope()
        self.second_package()
        profile = self.sdk.source_profile(root=self.root)
        self.assertEqual(profile["packages"], ["reviewed"])
        closure = self.sdk.runtime_dependency_closure(profile, root=self.root)
        self.assertEqual(closure, {})
        entries = {"soc/acme/unselected/drivers/unselected.c":
                   ("100644", "blob", "a" * 40)}
        self.assertEqual(self.sdk.owned_source_files(
            self.root, entries, profile=profile), ())

    def test_reference_assembly_requires_one_board_and_stays_with_its_owner(self):
        self.default_scope()
        (self.package / "soc.json").write_text(json.dumps({"variants": {"chip": {}}}))
        board = self.root / "boards/demo"
        assembly = board / "assemblies/app.toml"
        assembly.parent.mkdir(parents=True)
        facts = json.dumps({"soc_family": "reviewed", "soc": "chip"})
        (board / "board.json").write_text(facts)
        (self.root / "boards/other").mkdir()
        (self.root / "boards/other/board.json").write_text(facts)
        name = assembly.relative_to(self.root).as_posix()
        for selector, exported in (('board = "demo"', True),
                                   ('board_package = ".."', True),
                                   ('board = "other"', False)):
            with self.subTest(selector=selector):
                assembly.write_text('backend = "baremetal"\n' + selector)
                inputs = dict(self.sdk.resolve_selection(self.root).inputs)
                self.assertEqual(name in inputs, exported)
                if exported:
                    self.assertEqual(inputs[name][0], self.sdk.digest(assembly.read_bytes()))
        for selector in ('board = "demo"\nboard_package = ".."', 'board = "../demo"',
                         'board_package = "../../other"', 'board = "C:demo"',
                         'board = ""', ''):
            with self.subTest(selector=selector), self.assertRaises(self.sdk.SDKError):
                assembly.write_text('backend = "baremetal"\n' + selector)
                self.sdk.resolve_selection(self.root)

    def test_control_leaves_ship_without_adding_supplier_dependencies(self):
        from tools.configure import component_catalog
        from tools.dev.dependencies import required_submodules

        members = self.sdk.default_source_files()
        catalogue = component_catalog.load()
        # The default package already includes the selected board's CMSIS and HAL.
        base = self.sdk.resolve_selection(ROOT).direct_dependencies
        paths = required_submodules("sdk", root=ROOT)
        for leaf in ("motor", "current", "modulation", "axis", "drive"):
            with self.subTest(leaf=leaf):
                choice = leaf + "-control"
                self.assertIn(choice, catalogue)
                self.assertEqual(catalogue[choice].target, f"Nexus::{leaf.title()}Control")
                self.assertEqual(required_submodules(
                    "sdk", components=(choice,), root=ROOT), paths)
                self.assertEqual(self.sdk.resolve_selection(
                    ROOT, components=(choice,)).direct_dependencies, base)
                directory = f"components/control/{leaf}"
                for name in ("CMakeLists.txt", f"include/nexus/control/{leaf}.h",
                             f"src/{leaf}.c"):
                    self.assertIn(f"{directory}/{name}", members)

    def test_retired_component_choices_and_sources_are_absent_from_sdk(self):
        members = self.sdk.default_source_files()
        retired = ("components/ui/lvgl/",
                   "components/algorithms/cmsis_nn/",
                   "components/algorithms/include/nexus/algorithms/cmsis_nn.h",
                   "components/devices/ov2640/", "components/devices/wm8978/")
        self.assertFalse({name for name in members if name.startswith(retired)})
        for choice in ("cmsis-nn", "lvgl", "ov2640"):
            with self.subTest(choice=choice), self.assertRaisesRegex(
                    self.sdk.SDKError, "component"):
                self.sdk.resolve_selection(ROOT, components=(choice,))

    def test_component_selection_belongs_to_the_captured_source_root(self):
        from tools.dev.dependencies import required_submodules
        from tools.evidence.common import EvidenceError

        self.default_scope()
        path = self.root / "components/catalog.json"
        path.parent.mkdir()
        path.write_text(json.dumps({"schema_version": 1, "components": [
            {"id": "custom", "entry": "", "target": "Nexus::Custom"}]}))
        with self.subTest("prepare"), self.assertRaises(EvidenceError):
            required_submodules("sdk", components=("mqtt",), root=self.root)
        with self.subTest("package"), self.assertRaisesRegex(self.sdk.SDKError, "component"):
            self.sdk.resolve_selection(self.root, components=("mqtt",))
        self.assertEqual(required_submodules(
            "sdk", components=("custom",), root=self.root), ())
        selection = self.sdk.resolve_selection(self.root, components=("custom",))
        self.assertEqual(selection.direct_dependencies, ())
        path.write_text(json.dumps({"schema_version": 1, "components": []}))
        with self.assertRaisesRegex(self.sdk.SDKError, "selection changed"):
            self.sdk.runtime_dependency_closure(
                selection.profile, root=self.root, selection=selection)

    def test_ambiguous_component_cannot_select_a_supplier(self):
        from tools.dev.dependencies import required_submodules
        from tools.evidence.common import EvidenceError

        self.default_scope()
        path = self.root / "components/catalog.json"
        path.parent.mkdir()
        path.write_text('{"schema_version":1,"components":[{"id":"local",'
                        '"id":"mqtt","entry":"","target":"Nexus::Local"}]}')
        with self.assertRaisesRegex(self.sdk.SDKError, "Duplicate JSON key"):
            self.sdk.resolve_selection(self.root, components=("mqtt",))
        with self.assertRaises(EvidenceError):
            required_submodules("sdk", components=("mqtt",), root=self.root)

    def test_package_suppliers_are_selected_once_per_source_snapshot(self):
        from tools.maintenance import source_selection

        self.default_scope()
        selector = source_selection.runtime_selection
        with patch.object(source_selection, "runtime_selection", wraps=selector) as select:
            selection = self.sdk.resolve_selection(self.root)
            self.assertEqual(self.sdk.runtime_dependency_closure(
                selection.profile, root=self.root, selection=selection), {})
            self.assertEqual(select.call_count, 1)
            self.sdk.resolve_selection(self.root)
            self.assertEqual(select.call_count, 2)

    def test_source_selection_cannot_certify_another_root_profile_or_changed_input(self):
        self.default_scope()
        selection = self.sdk.resolve_selection(self.root)
        other = {**selection.profile, "backend": "freertos"}
        for root, profile in ((ROOT, selection.profile), (self.root, other)):
            with self.subTest(root=root, profile=profile):
                with self.assertRaisesRegex(ValueError, "selection"):
                    self.sdk.dependency_required_files(root, profile, selection=selection)
        path = self.package / "package.json"
        replacement = path.with_suffix(".copy")
        replacement.write_bytes(path.read_bytes())
        replacement.replace(path)
        with self.assertRaisesRegex(ValueError, "selection"):
            self.sdk.dependency_required_files(self.root, selection.profile, selection=selection)
        self.assertEqual(self.sdk.dependency_required_files(self.root, selection.profile), ())

    def test_device_lock_checks_common_headers_and_notices_after_map_rehash(self):
        from tools.maintenance.source_catalogue import dependency

        item = dependency("stm32f1_cmsis")
        raw = (ROOT / item.source_lock).read_bytes()
        lock = json.loads(raw)
        exports = self.sdk.suppliers.project([item], {}, lambda name: raw)
        files = {item.path + "/" + k: v["sha256"] for k, v in lock["files"].items()}
        record = {"path": item.path, "commit": lock["commit"], "tree": "1" * 40}
        self.assertEqual(self.sdk.suppliers.check_exports(exports, files, [record]), set(files))
        for name in ("Include/system_stm32f1xx.h", item.notice):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "supplier bytes"):
                other = {**files, item.path + "/" + name: self.sdk.digest(b"changed")}
                self.sdk.suppliers.check_exports(exports, other, [record])

    def test_a_device_lock_cannot_be_reused_at_an_unrelated_supplier_mount(self):
        from tools.maintenance.source_catalogue import dependency

        item = dependency("stm32f1_cmsis")
        other = (ROOT / "dependencies/stm32h7.lock.json").read_bytes()
        with self.assertRaisesRegex(ValueError, "supplier"):
            self.sdk.suppliers.project([item], {}, lambda name: other)

    def test_reviewed_export_can_add_a_nested_header_only_with_a_new_lock(self):
        from dataclasses import replace
        from tools.maintenance.source_catalogue import dependency

        item = dependency("cmsis_core")
        lock = json.loads((ROOT / item.source_lock).read_bytes())
        member = "CMSIS/Core/Include/m-profile/internal/detail.h"
        lock["files"][member] = self.sdk.digest(b"/* deliberate new header */")
        raw = json.dumps(lock).encode()
        with self.assertRaisesRegex(ValueError, "supplier lock"):
            self.sdk.suppliers.project([item], {}, lambda name: raw)
        approved = replace(item, sdk_export_sha256=self.sdk.digest(raw))
        exports = self.sdk.suppliers.project([approved], {}, lambda name: raw)
        self.assertIn(member, exports[item.path].names)
        files = {item.path + "/" + k: v for k, v in lock["files"].items()}
        record = {k: lock[k] for k in ("path", "commit", "tree")}
        self.assertEqual(self.sdk.suppliers.check_exports(exports, files, [record]), set(files))
        for key in ("commit", "tree"):
            with self.subTest(key=key), self.assertRaisesRegex(ValueError, "supplier Git"):
                self.sdk.suppliers.check_exports(exports, files, [{**record, key: "0" * 40}])

    def test_device_inputs_follow_the_selected_package_catalog(self):
        profile = self.sdk.source_profile(root=ROOT)
        required = self.sdk.dependency_required_files(ROOT, profile)
        self.assertIn("vendors/st/cmsis_device_f4/Include/stm32f446xx.h", required)
        self.assertIn("vendors/st/cmsis_device_f4/Source/Templates/gcc/"
                      "startup_stm32f446xx.s", required)

    def test_archive_catalog_members_match_the_locked_import(self):
        self.default_scope()
        manifest = self.package / "package.json"
        data = json.loads(manifest.read_text())
        data["dependencies"] = {"cmsis_core": "cmsis_core"}
        data["facts"]["device_catalog"] = "devices.json"
        manifest.write_text(json.dumps(data))
        catalog = json.loads((ROOT / "soc/gd32/gd32f4xx/facts/devices.json").read_bytes())
        lock = Path(catalog["sdk"]["directory"]) / "source.lock.json"
        (self.root / lock).parent.mkdir(parents=True)
        (self.root / lock).write_bytes((ROOT / lock).read_bytes())
        (self.package / "soc.json").write_text(json.dumps({"source_lock": lock.as_posix()}))
        path = self.package / "devices.json"
        path.write_text(json.dumps(catalog))
        startup = catalog["devices"][-1]["startup"]
        expected = catalog["inputs"][startup]
        selected = self.sdk.resolve_selection(self.root)
        self.assertEqual(selected.device_inputs[(lock.parent / startup).as_posix()],
                         expected["sha256"])
        supplier = catalog["sdk"]
        self.assertEqual(selected.catalog_core_commits,
                         {supplier["core_directory"]: supplier["core_commit"]})
        with self.assertRaisesRegex(self.sdk.SDKError, "Core commit"):
            self.sdk.resolve_selection(self.root, entries={
                supplier["core_directory"]: ("160000", "commit", "0" * 40)})
        for change in ({"bytes": expected["bytes"] + 1}, {"sha256": "0" * 64}):
            with self.subTest(change=change):
                catalog["inputs"][startup] = {**expected, **change}
                path.write_text(json.dumps(catalog))
                with self.assertRaisesRegex(self.sdk.SDKError, "catalog member"):
                    self.sdk.resolve_selection(self.root)

    def test_unrelated_package_does_not_export_f4_verification_fixtures(self):
        self.default_scope()
        self.assertFalse(self.sdk.selected(
            "tests/integration/assemblies/stm32f4_family/f479ni.toml", root=self.root))

    def test_installed_contracts_must_belong_to_a_selected_package(self):
        self.default_scope()
        selected = self.sdk.resolve_selection(self.root)
        foreign = "tests/integration/assemblies/stm32f4_family/f446ze.toml"
        with self.assertRaisesRegex(self.sdk.SDKError, "Unselected.*contract"):
            self.sdk.check_selected_source_scope(selected, (foreign,), {foreign: "digest"})

    def test_paired_hal_checker_follows_its_selected_supplier(self):
        self.default_scope()
        checker = "tools/maintenance/stm32f4_hal_lock.py"
        self.assertFalse(self.sdk.selected(checker, root=self.root))
        self.assertTrue(self.sdk.selected(checker, root=ROOT))

    def test_explicit_package_selection_does_not_pull_default_suppliers(self):
        self.default_scope()
        self.second_package()
        profile = self.sdk.source_profile(root=self.root, packages=("unselected",))
        self.assertEqual(profile["packages"], ["unselected"])
        closure = self.sdk.runtime_dependency_closure(profile, root=self.root)
        self.assertEqual(set(closure), {"vendors/st/stm32f4_hal"})
        for packages in (("unknown",), ("reviewed", "reviewed"), (), "reviewed"):
            with self.subTest(packages=packages), self.assertRaises(self.sdk.SDKError):
                self.sdk.source_profile(root=self.root, packages=packages)

    def test_selected_f4_retains_its_authoritative_configuration_code_closure(self):
        from tools.configure.dependencies import source_names
        expected = set(source_names("platform", "stm32f4", sdk=True))
        selection = self.sdk.resolve_selection(ROOT)
        entries = {name: ("100644", "blob", "a" * 40) for name in expected}
        members = set(self.sdk.owned_source_files(ROOT, entries,
                                                  selection=selection))
        self.assertEqual(expected, members,
            "The F4 SDK must retain the adapter needed by its own resolver")

    def test_data_only_sdk_keeps_common_tools_without_loading_legacy_families(self):
        from tools.configure.dependencies import source_names
        from tools.configure.providers import descriptor
        common = set(source_names("platform", None, sdk=True))
        legacy = set(source_names("platform", "stm32f4", sdk=True)) - common
        self.default_scope()
        entries = {name: ("100644", "blob", "a" * 40)
                   for name in common | legacy}
        with patch.object(descriptor, "maintained", side_effect=AssertionError(
                "An unselected legacy provider was loaded")):
            with patch.object(descriptor, "families", side_effect=AssertionError(
                    "Unselected provider families were enumerated")):
                selection = self.sdk.resolve_selection(self.root)
                members = set(self.sdk.owned_source_files(self.root, entries,
                                                          selection=selection))
        self.assertEqual(members, common)

    def committed_package(self):
        driver = self.package / "drivers/new_ip.c"
        driver.parent.mkdir()
        driver.write_text("int reviewed_driver(void) { return 0; }\n")
        for arguments in (("init", "--quiet"), ("add", "."),
                          ("-c", "user.name=Nexus Test", "-c",
                           "user.email=nexus-test@example.invalid", "commit",
                           "--quiet", "-m", "fixture: reviewed package")):
            subprocess.run(("git", "-C", str(self.root), *arguments),
                           check=True, capture_output=True)
        return driver.relative_to(self.root).as_posix()

    def exclude_committed_driver(self):
        manifest = self.package / "package.json"
        value = json.loads(manifest.read_text())
        value["exports"]["exclude"].append("drivers")
        manifest.write_text(json.dumps(value))

    def test_publishable_member_selection_uses_committed_package_policy(self):
        driver = self.committed_package()
        entries = self.sdk.tree_entries(self.root)
        self.exclude_committed_driver()
        try:
            members = self.sdk.snapshot_files(self.root, entries,
                profile={"backend": "baremetal", "components": [],
                         "host_support": False, "packages": ["reviewed"]})
        except self.sdk.SDKError:
            return  # A changed author policy may reject, never omit the driver.
        self.assertIn(driver, members,
            "A live export edit changed the published committed-tree scope")

    def test_publishable_snapshot_rejects_export_policy_changed_after_admission(self):
        self.committed_package()
        revision = self.sdk.git(self.root, "rev-parse", "HEAD").decode().strip()
        self.exclude_committed_driver()
        with self.assertRaises(self.sdk.SDKError):
            self.sdk.verify_preparation_snapshot(self.root, revision, None)

    def test_captured_package_selection_survives_no_live_rediscovery(self):
        self.default_scope()
        driver = self.committed_package()
        entries = self.sdk.tree_entries(self.root)
        selection = self.sdk.resolve_selection(self.root, entries=entries)
        revision = self.sdk.git(self.root, "rev-parse", "HEAD").decode().strip()
        manifest = self.package / "package.json"
        original = manifest.read_bytes()
        self.exclude_committed_driver()
        members = self.sdk.snapshot_files(self.root, entries, selection=selection)
        self.assertIn(driver, members)
        manifest.write_bytes(original)
        with self.assertRaises(self.sdk.SDKError):
            self.sdk.verify_preparation_snapshot(self.root, revision, None,
                                                  selection=selection)

    def test_installed_scope_rejects_unselected_package_source(self):
        self.default_scope()
        self.second_package()
        selection = self.sdk.resolve_selection(self.root)
        unexpected = "soc/acme/unselected/drivers/other.c"
        for members in ((unexpected,), ("core/request.c",)):
            with self.subTest(members=members), self.assertRaises(self.sdk.SDKError):
                self.sdk.check_selected_source_scope(
                    selection, members, {unexpected: "a" * 64,
                                         "core/request.c": "b" * 64})

    def test_multi_package_ownership_keeps_exclusions_with_their_owner(self):
        self.default_scope()
        other = self.second_package()
        packages = self.sdk.source_packages
        reviewed, unselected = (packages.load(path / "package.json")
                                for path in (self.package, other))
        for candidate, expected in (
                (self.package / "drivers/new.c", True),
                (self.package / "testing/private.c", False),
                (self.package / "testing_more/public.c", True),
                (other / "drivers/new.c", True),
                (other / "testing/private.c", False),
                (other / "../reviewed/drivers/new.c", False),
                (other.parent / "other/drivers/new.c", False)):
            with self.subTest(candidate=candidate):
                for owners in ((unselected, reviewed), (reviewed, unselected)):
                    self.assertEqual(packages.exports_any(owners, candidate), expected)

    def test_tracked_import_scope_comes_only_from_selected_package_facts(self):
        self.default_scope()
        (self.package / "soc.json").write_text(json.dumps({
            "source_lock": "vendors/acme/reviewed/source.lock.json"}))
        profile = self.sdk.source_profile(root=self.root)
        self.assertEqual(self.sdk.reviewed_import_directories(
            root=self.root, profile=profile), ("vendors/acme/reviewed",))
        entries = {"vendors/acme/reviewed/driver.c": ("100644", "blob", "a" * 40),
                   "vendors/acme/inventory/driver.c": ("100644", "blob", "b" * 40)}
        self.assertEqual(self.sdk.owned_source_files(self.root, entries, profile=profile),
                         ("vendors/acme/reviewed/driver.c",))

    def test_import_scope_is_projected_once_for_a_selection(self):
        self.default_scope()
        lock = "vendors/acme/reviewed/source.lock.json"
        facts = self.package / "soc.json"
        facts.write_text(json.dumps({"source_lock": lock}))
        entries = {f"vendors/acme/{group}/{n}.c": ("100644", "blob", "a" * 40)
                   for group in ("reviewed", "reviewed2") for n in range(8)}
        with patch.object(self.sdk, "PurePosixPath",
                          wraps=self.sdk.PurePosixPath) as paths:
            selection = self.sdk.resolve_selection(self.root)
            self.assertEqual(self.sdk.owned_source_files(
                self.root, entries, selection=selection),
                tuple(f"vendors/acme/reviewed/{n}.c" for n in range(8)))
            self.assertEqual(self.sdk.reviewed_import_directories(
                selection=selection), ("vendors/acme/reviewed",))
            self.assertEqual(sum(call.args == (lock,) for call in paths.call_args_list), 1)
        facts.write_text(json.dumps({"source_lock": lock.replace("reviewed", "reviewed2")}))
        self.assertEqual(self.sdk.owned_source_files(self.root, entries),
                         tuple(f"vendors/acme/reviewed2/{n}.c" for n in range(8)))

    def test_regular_read_prepares_path_once_but_rechecks_after_read(self):
        name = "soc/acme/reviewed/soc.json"
        target = self.root / name
        read = Path.read_bytes

        def replace(path):
            data = read(path)
            replacement = path.with_suffix(".replacement")
            replacement.write_bytes(data)
            replacement.replace(path)
            return data

        with patch.object(self.sdk, "safe_relative",
                          wraps=self.sdk.safe_relative) as normalized:
            with patch.object(Path, "read_bytes", new=replace):
                with self.assertRaisesRegex(ValueError, "changed during read"):
                    self.sdk.stable_file(self.root, name)
            normalized.assert_called_once_with(name)
        target.write_bytes(b"new bytes")
        self.assertEqual(self.sdk.stable_file(self.root, name)[0], b"new bytes")

    def test_publishable_import_fact_matches_the_same_source_tree(self):
        self.default_scope()
        self.committed_package()
        entries = self.sdk.tree_entries(self.root)
        (self.package / "soc.json").write_text(json.dumps({
            "source_lock": "vendors/acme/unreviewed/source.lock.json"}))
        with self.assertRaises(self.sdk.SDKError):
            self.sdk.resolve_selection(self.root, entries=entries)

    def test_new_package_driver_is_exported_without_common_tool_edits(self):
        entries = {
            "soc/acme/reviewed/drivers/new_ip.c": ("100644", "blob", "a" * 40),
            "soc/acme/reviewed/private/new_ip.h": ("100644", "blob", "b" * 40),
            "soc/acme/reviewed/testing/model.c": ("100644", "blob", "c" * 40),
            "soc/acme/unselected/drivers/other.c": ("100644", "blob", "d" * 40),
        }
        members = self.sdk.owned_source_files(self.root, entries,
            profile={"backend": "baremetal", "components": [],
                     "host_support": False, "packages": ["reviewed"]})
        self.assertEqual(set(members), {
            "soc/acme/reviewed/drivers/new_ip.c",
            "soc/acme/reviewed/private/new_ip.h"})

    def test_export_declaration_rejects_rehashed_file_map_omission(self):
        declaration = {"members": ["core/src/request.c"], "packages": []}
        with self.assertRaisesRegex(self.sdk.SDKError, "missing required sources"):
            self.sdk.check_source_exports(declaration, {})
        self.assertEqual(self.sdk.check_source_exports(
            declaration, {"core/src/request.c": "a" * 64}),
            ("core/src/request.c",))

    def test_export_declaration_rejects_unsafe_duplicate_or_unlisted_package(self):
        for declaration in (
                {"members": ["../escape.c"], "packages": []},
                {"members": ["core/a.c", "core/a.c"], "packages": []},
                {"members": ["core/a.c"], "packages": [
                    {"id": "reviewed", "manifest": "soc/acme/reviewed/package.json"}]},
                {"members": ["core/a.c"], "packages": [], "unknown": 1}):
            with self.subTest(declaration=declaration):
                with self.assertRaises(self.sdk.SDKError):
                    self.sdk.check_source_exports(
                        declaration, {"core/a.c": "a" * 64})


if __name__ == "__main__":
    unittest.main()
