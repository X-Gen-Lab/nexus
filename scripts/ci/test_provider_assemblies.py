"""Reject incomplete or stale selected-provider assembly evidence."""

from pathlib import Path
import contextlib
from copy import deepcopy
import hashlib
import io
import json
import os
import signal
import sys
import tempfile
import threading
import unittest.mock

from scripts.ci import provider_assemblies as gate
from tools.evidence.common import EvidenceError
from tools.evidence import identity as source_identity
from tools.evidence.common import file_identity
from tools.configure import configure


ROOT = Path(__file__).resolve().parents[2]
USB = ROOT / "tests/integration/assemblies/usb_assembly/stm32-zg.toml"


class LinkedBundleAdmission(unittest.TestCase):
    def setUp(self):
        temporary = self.enterContext(tempfile.TemporaryDirectory())
        self.root = Path(temporary)
        self.build = self.root / "build"
        self.generated = self.build / "nexus/generated"
        assembly = ROOT / "tools/configure/assemblies/qiming-baremetal-empty.toml"
        self.resolved = configure.configure(assembly, self.generated)
        self.elf = self.build / "bin/fixture.elf"
        self.elf.parent.mkdir()
        self.elf.write_bytes(b"ELF is measured at the independent tool boundary")
        self.report = {"resolved": file_identity(self.generated / "resolved.json")}
        self.measure = self.enterContext(unittest.mock.patch.object(
            gate.resources, "measure", side_effect=RuntimeError("measurement reached")))

    def inspect(self):
        self.elf.with_suffix(".resources.json").write_text(json.dumps(self.report))
        return gate.inspect(self.build, {"resolved": self.resolved}, Path("cc"))

    def test_current_bundle_is_selected_from_the_postlink_identity(self):
        with self.assertRaisesRegex(RuntimeError, "measurement reached"):
            self.inspect()
        self.measure.assert_called_once_with(
            self.elf, self.generated / "resolved.json",
            self.generated / "resource-budget.json", require_cpu=True)

    def test_stale_postlink_identity_cannot_reach_measurement(self):
        original = deepcopy(self.report)
        for field, value in (("sha256", "0" * 64), ("size", 1)):
            with self.subTest(field=field):
                self.report = deepcopy(original)
                self.report["resolved"][field] = value
                with self.assertRaisesRegex(EvidenceError, "artifact identity changed"):
                    self.inspect()
                self.measure.assert_not_called()

    def test_report_cannot_select_a_foreign_or_aliased_bundle(self):
        original = deepcopy(self.report)
        foreign = self.root / "resolved.json"
        foreign.write_bytes((self.generated / "resolved.json").read_bytes())
        paths = (str(foreign), "nexus/generated/resolved.json",
                 str(self.generated / ".." / "generated/resolved.json"))
        for path in paths:
            with self.subTest(path=path):
                self.report = deepcopy(original)
                self.report["resolved"]["path"] = path
                with self.assertRaisesRegex(EvidenceError, "inside the selected build"):
                    self.inspect()
                self.measure.assert_not_called()


class USBRemoteCompileSelection(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixtures = gate.validate_fixtures(ROOT, [
            USB.with_name("stm32-ve.toml"), USB.with_name("stm32-ve-remote.toml")])

    def setUp(self):
        self.macro = "NEXUS_STM32F4_USB_REMOTE_WAKEUP"
        self.device = ROOT / (
            "drivers/ip/dwc_otg_device/usb_device_controller.c")
        self.resolved = deepcopy(self.fixtures[1]["resolved"])

    def entry(self, flags=(), *, source=None, owner="nexus_soc_stm32f4"):
        source = self.device if source is None else source
        output = f"CMakeFiles/{owner}.dir/{source.name}.obj"
        return {"directory": str(ROOT), "file": str(source), "output": output,
                "arguments": ["arm-none-eabi-gcc", *flags, "-c", str(source),
                              "-o", output]}

    def test_selected_capability_uses_every_private_dcd_compilation(self):
        selected = self.entry(["-D" + self.macro + "=1"])
        separate = self.entry(["-D", self.macro + "=1"])
        gate.require_usb_remote_selection(self.resolved, [selected, separate])

    def test_selected_capability_requires_actual_dcd_compilation(self):
        with self.assertRaisesRegex(EvidenceError, "USB remote"):
            gate.require_usb_remote_selection(self.resolved, [])

    def test_one_enabled_context_cannot_hide_another_disabled_context(self):
        selected = self.entry(["-D" + self.macro + "=1"])
        for flags in ([], ["-D" + self.macro + "=0"]):
            with self.subTest(flags=flags), \
                    self.assertRaisesRegex(EvidenceError, "USB remote"):
                gate.require_usb_remote_selection(
                    self.resolved, [selected, self.entry(flags)])

    def test_duplicate_conflicting_or_undefined_selection_is_not_enabled(self):
        enabled = "-D" + self.macro + "=1"
        for flags in ([enabled, enabled],
                      [enabled, "-D" + self.macro + "=0"],
                      [enabled, "-U" + self.macro],
                      [enabled, "-U", self.macro],
                      ["-D" + self.macro],
                      ["-U" + self.macro, enabled]):
            with self.subTest(flags=flags), \
                    self.assertRaisesRegex(EvidenceError, "USB remote"):
                gate.require_usb_remote_selection(self.resolved, [self.entry(flags)])

    def test_private_selection_cannot_escape_into_consumer_or_vendor_target(self):
        enabled = "-D" + self.macro + "=1"
        for owner in ("usb_controller_fixture", "vendor_usb"):
            with self.subTest(owner=owner), \
                    self.assertRaisesRegex(EvidenceError, "USB remote"):
                gate.require_usb_remote_selection(self.resolved, [
                    self.entry([enabled]), self.entry([enabled],
                        source=USB.parent / "controller_main.c", owner=owner)])

    def test_default_can_omit_or_explicitly_disable_optional_algorithm(self):
        self.resolved = deepcopy(self.fixtures[0]["resolved"])
        for flags in ([], ["-D" + self.macro + "=0"]):
            with self.subTest(flags=flags):
                gate.require_usb_remote_selection(self.resolved, [self.entry(flags)])
        with self.assertRaisesRegex(EvidenceError, "USB remote"):
            gate.require_usb_remote_selection(self.resolved, [
                self.entry(["-D" + self.macro + "=1"])])

    def test_command_form_and_relative_source_still_require_real_selection(self):
        import shlex
        entry = self.entry(["-D", self.macro + "=1"])
        entry["file"] = str(self.device.relative_to(ROOT))
        entry["command"] = shlex.join(entry.pop("arguments"))
        gate.require_usb_remote_selection(self.resolved, [entry])
        entry["command"] += " -U" + self.macro
        with self.assertRaisesRegex(EvidenceError, "USB remote"):
            gate.require_usb_remote_selection(self.resolved, [entry])


class USBPackageSourceSelection(unittest.TestCase):
    def test_usb_compile_audit_uses_declared_package_and_actual_ops_source(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            package = root / "soc/acme/reviewed"
            source = package / "transports/controller.c"
            source.parent.mkdir(parents=True)
            for name in ("soc.json", "routes.json"):
                (package / name).write_text("{}\n")
            (package / "CMakeLists.txt").write_text("# Fixture entry.\n")
            (package / "package.json").write_text(json.dumps({
                "schema_version": 1, "interface_version": 2, "id": "reviewed",
                "family": "stm32f4", "vendor": "acme", "source_directory": ".",
                "facts": {"soc": "soc.json", "routes": "routes.json"},
                "dependencies": {},
                "cmake": {"entry": "CMakeLists.txt", "target": "reviewed_usb"},
                "exports": {"roots": ["."], "exclude": []}}))
            public = root / "io/include/nexus/io/usb.h"
            public.parent.mkdir(parents=True)
            public.write_text("typedef struct { int (*start)(void*); } "
                "nx_usb_device_ops_t; typedef struct { "
                "const nx_usb_device_ops_t* ops; void* context; } nx_usb_device_t;")
            source.write_text("const nx_usb_device_ops_t nx_usb_fs_device_ops = "
                              "{.start = actual_start};\n")
            selected = {"soc_family": "stm32f4", "controllers": [
                {"kind": "usb_device", "remote_wakeup": True}]}
            entry = {"directory": str(root), "file": str(source),
                "output": "CMakeFiles/reviewed_usb.dir/transports/controller.c.obj",
                "arguments": ["cc", "-DNEXUS_STM32F4_USB_REMOTE_WAKEUP=1",
                              "-c", str(source)]}
            gate.require_usb_remote_selection(selected, [entry], root=root)


class FixtureAdmission(unittest.TestCase):
    def test_missing_authored_fixture_fails_closed(self):
        with self.assertRaises(EvidenceError):
            gate.validate_fixtures(ROOT, [
                ROOT / "tests/integration/assemblies/stm32_assembly/missing.toml"])

    def test_unselected_inventory_does_not_mask_real_tool_admission(self):
        source = source_identity.observe_git_source(ROOT)
        path = 'vendors/st/cmsis_device_u5'
        source['submodules'] = [
            '-' + line[1:].split()[0] + ' ' + path
            if line.split()[1] == path else line
            for line in source['submodules']]
        self.assertTrue(any(line.startswith('-') and path in line
                            for line in source['submodules']))
        environment = {key: value for key, value in os.environ.items()
                       if not key.startswith('GIT_')}
        with tempfile.TemporaryDirectory() as directory, \
                unittest.mock.patch.dict(os.environ, environment, clear=True), \
                unittest.mock.patch.object(source_identity,
                    'observe_git_source', return_value=source), \
                unittest.mock.patch.object(gate.arch_compile, 'tools',
                    side_effect=EvidenceError('tool admission reached')):
            output = Path(directory) / 'audit'
            self.assertEqual(gate.run(ROOT, [USB], 'missing-compiler', output), 1)
            report = json.loads((output / 'report.json').read_text())
        self.assertEqual(report['error'], 'tool admission reached')
        self.assertEqual(report['source_before'], source)
        self.assertEqual(report['status'], 'failed')

    def test_missing_selected_sdk_rejects_before_source_observation(self):
        environment = {key: value for key, value in os.environ.items()
                       if not key.startswith('GIT_')}
        with tempfile.TemporaryDirectory() as directory, \
                unittest.mock.patch.dict(os.environ, environment, clear=True), \
                unittest.mock.patch.object(configure, 'dependency_identity',
                    side_effect=configure.ConfigurationError('selected SDK missing')), \
                unittest.mock.patch.object(source_identity,
                    'observe_git_source') as observe:
            output = Path(directory) / 'audit'
            self.assertEqual(gate.run(ROOT, [USB], 'missing-compiler', output), 1)
            report = json.loads((output / 'report.json').read_text())
        self.assertIn('selected SDK missing', report['error'])
        observe.assert_not_called()

    def test_empty_matrix_is_a_failure(self):
        with self.assertRaisesRegex(EvidenceError, "nonempty"):
            gate.validate_fixtures(ROOT, [])

    def test_duplicate_input_is_not_two_executions(self):
        with self.assertRaisesRegex(EvidenceError, "duplicate"):
            gate.validate_fixtures(ROOT, [USB, USB])

    def test_family_filter_must_match_resolved_authority(self):
        with self.assertRaisesRegex(EvidenceError, "family"):
            gate.validate_fixtures(ROOT, [USB], family="gd32f470")

    def test_real_authored_input_is_resolved_without_rewriting(self):
        before = USB.read_bytes()
        rows = gate.validate_fixtures(ROOT, [USB], family="stm32f4")
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["resolved"]["part"], "STM32F407ZGT6")
        self.assertEqual(rows[0]["resolved"]["backend"], "baremetal")
        self.assertEqual(USB.read_bytes(), before)

    def test_model_only_directory_is_not_an_assembly_graph(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "tests/integration") as directory:
            path = Path(directory) / "fixture.toml"
            path.write_text('schema=2\n')
            with self.assertRaisesRegex(EvidenceError, "CMakeLists"):
                gate.validate_fixtures(ROOT, [path])

    def test_unowned_external_fixture_is_refused(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "fixture.toml"
            path.write_text('schema=2\n')
            with self.assertRaisesRegex(EvidenceError, "owned"):
                gate.validate_fixtures(ROOT, [path])

    def test_symlink_input_is_refused_before_resolution(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "tests/integration") as directory:
            path = Path(directory) / "alias.toml"
            path.symlink_to(USB)
            with self.assertRaisesRegex(EvidenceError, "symlink"):
                gate.validate_fixtures(ROOT, [path])


class ExplicitProjectAdmission(unittest.TestCase):
    def setUp(self):
        self.assembly = ROOT / (
            "tools/configure/assemblies/qiming-baremetal-uart.toml")
        self.project = ROOT / "tests/integration/assemblies/stm32_assembly"

    def test_canonical_input_uses_the_explicit_owned_project(self):
        before = self.assembly.read_bytes()
        rows = gate.validate_fixtures(
            ROOT, [self.assembly], project=self.project, family="stm32f4")
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["project"], str(self.project))
        self.assertEqual(rows[0]["resolved"]["part"], "STM32F407ZGT6")
        self.assertEqual(self.assembly.read_bytes(), before)

    def test_canonical_input_without_project_remains_rejected(self):
        with self.assertRaises(EvidenceError):
            gate.validate_fixtures(ROOT, [self.assembly])

    def test_legacy_input_can_use_an_explicit_owned_project(self):
        rows = gate.validate_fixtures(ROOT, [USB], project=USB.parent)
        self.assertEqual(rows[0]["project"], str(USB.parent))

    def test_external_project_cannot_select_a_source_graph(self):
        with tempfile.TemporaryDirectory() as directory:
            project = Path(directory)
            (project / "CMakeLists.txt").write_text("project(foreign)\n")
            with self.assertRaisesRegex(EvidenceError, "project"):
                gate.validate_fixtures(ROOT, [self.assembly], project=project)

    def test_missing_and_symlink_project_are_rejected(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "tests/integration") as directory:
            project = Path(directory)
            with self.assertRaisesRegex(EvidenceError, "CMakeLists"):
                gate.validate_fixtures(ROOT, [self.assembly], project=project)
            alias = project / "alias"
            alias.symlink_to(self.project, target_is_directory=True)
            with self.assertRaisesRegex(EvidenceError, "symlink"):
                gate.validate_fixtures(ROOT, [self.assembly], project=alias)

    def test_dotdot_fixture_alias_cannot_count_as_an_execution(self):
        alias = self.assembly.parent / ".." / "assemblies" / self.assembly.name
        with self.assertRaisesRegex(EvidenceError, "path|alias"):
            gate.validate_fixtures(ROOT, [alias], project=self.project)

    def test_canonical_duplicate_is_not_another_execution(self):
        with self.assertRaisesRegex(EvidenceError, "duplicate"):
            gate.validate_fixtures(ROOT, [self.assembly, self.assembly],
                                   project=self.project)

    def test_external_fixture_is_rejected_with_an_owned_project(self):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "foreign.toml"
            source.write_text('schema = 2\n')
            with self.assertRaisesRegex(EvidenceError, "owned|fixture"):
                gate.validate_fixtures(ROOT, [source], project=self.project)

    def test_native_canonical_is_not_an_arm_fixture(self):
        with tempfile.TemporaryDirectory(dir=ROOT / "tests/integration") as directory:
            source = Path(directory) / "native.toml"
            source.write_text((ROOT / "tests/support/native/assemblies/native.toml").read_text())
            with self.assertRaisesRegex(EvidenceError, "host model"):
                gate.validate_fixtures(ROOT, [source], project=self.project)

    def test_explicit_canonical_input_requires_schema_two(self):
        with tempfile.NamedTemporaryFile(
                dir=self.assembly.parent, suffix=".toml", mode="w") as stream:
            stream.write('schema = 1\n')
            stream.flush()
            with self.assertRaisesRegex(EvidenceError, "schema"):
                gate.validate_fixtures(ROOT, [Path(stream.name)],
                                       project=self.project)

    def test_explicit_project_files_belong_to_the_stale_input_guard(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(root)\n")
            project = root / "tests/integration/explicit"
            project.mkdir(parents=True)
            (project / "CMakeLists.txt").write_text("project(selected)\n")
            main = project / "main.c"
            main.write_text("int main(void) { return 0; }\n")
            fixture = {"assembly": str(root / "tools/configure/assembly.toml"),
                       "project": str(project), "inputs": [],
                       "resolved": {"source_dependencies": []}}
            before = gate.source_inputs(root, [fixture])
            self.assertIn(str(main), {row["path"] for row in before})
            main.write_text("int main(void) { return 1; }\n")
            with self.assertRaisesRegex(EvidenceError, "snapshot"):
                gate.verify_snapshot(root, [fixture], before)

    def test_dotdot_output_is_refused_before_creating_any_directory(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            output = root / "build" / ".." / "source" / "generated"
            with self.assertRaisesRegex(EvidenceError, "path|source"):
                gate.fresh_output(output, root)
            self.assertFalse((root / "source").exists())

    def test_cli_repeated_project_rejects_before_running_the_matrix(self):
        with unittest.mock.patch.object(gate, "run") as run, \
                contextlib.redirect_stderr(io.StringIO()), \
                self.assertRaises(SystemExit) as failure:
            gate.main(["--fixture", str(self.assembly), "--output", "unused",
                       "--project", str(self.project),
                       "--project", str(self.project)])
        self.assertEqual(failure.exception.code, 2)
        run.assert_not_called()

    def test_cli_default_inherits_outer_build_jobs(self):
        with unittest.mock.patch.dict(os.environ, {"NEXUS_BUILD_JOBS": "1",
                                         "CMAKE_BUILD_PARALLEL_LEVEL": "9"}), \
                unittest.mock.patch.object(gate, "run", return_value=0) as run:
            result = gate.main(["--fixture", str(USB), "--output", "unused"])
        self.assertEqual(result, 0)
        self.assertEqual(run.call_args.kwargs["parallel"], 1)

    def test_explicit_cli_allocation_overrides_outer_default(self):
        with unittest.mock.patch.dict(os.environ, {"NEXUS_BUILD_JOBS": "1"}), \
                unittest.mock.patch.object(gate, "run", return_value=0) as run:
            result = gate.main(["--fixture", str(USB), "--output", "unused",
                                "--parallel", "3"])
        self.assertEqual(result, 0)
        self.assertEqual(run.call_args.kwargs["parallel"], 3)

    def test_cli_passes_the_explicit_project_without_family_inference(self):
        with unittest.mock.patch.object(gate, "run", return_value=0) as run:
            self.assertEqual(gate.main([
                "--fixture", str(self.assembly), "--output", "unused",
                "--project", str(self.project)]), 0)
        self.assertEqual(run.call_args.kwargs["project"], self.project)
        self.assertIsNone(run.call_args.kwargs["family"])


    def test_hardlinked_canonical_aliases_are_rejected_before_resolution(self):
        descriptor, name = tempfile.mkstemp(
            dir=self.assembly.parent, suffix=".toml")
        os.close(descriptor)
        alias = Path(name)
        alias.unlink()
        os.link(self.assembly, alias)
        try:
            for selected in ([self.assembly], [alias],
                             [self.assembly, alias]):
                with self.subTest(selected=[path.name for path in selected]):
                    with self.assertRaisesRegex(EvidenceError, "hardlink"):
                        gate.validate_fixtures(
                            ROOT, selected, project=self.project)
        finally:
            alias.unlink()

    def test_hardlinked_project_entry_cannot_authorize_a_source_graph(self):
        with tempfile.TemporaryDirectory(
                dir=ROOT / "tests/integration") as name:
            project = Path(name)
            original = project / "selected.cmake"
            original.write_text("project(selected)\n")
            os.link(original, project / "CMakeLists.txt")
            with self.assertRaisesRegex(EvidenceError, "hardlink"):
                gate.validate_fixtures(
                    ROOT, [self.assembly], project=project)

    def test_every_owned_project_input_invalidates_a_stale_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(root)\n")
            project = root / "tests/integration/explicit"
            project.mkdir(parents=True)
            (project / "CMakeLists.txt").write_text(
                "project(selected)\n"
                "add_executable(selected main.cpp)\n"
                "configure_file(template.in generated.h)\n"
                "file(STRINGS build-options SELECTED_OPTIONS)\n")
            inputs = ("main.cpp", "selected.inc", "template.in",
                      "build-options")
            for name in inputs:
                (project / name).write_text("original selected input\n")
            fixture = {"assembly": str(root / "tools/configure/assembly.toml"),
                       "project": str(project), "inputs": [],
                       "resolved": {"source_dependencies": []}}
            for name in inputs:
                with self.subTest(name=name):
                    path = project / name
                    before = gate.source_inputs(root, [fixture])
                    path.write_text("changed selected input\n")
                    with self.assertRaisesRegex(EvidenceError, "snapshot"):
                        gate.verify_snapshot(root, [fixture], before)
                    self.assertIn(str(path), {row["path"] for row in before})
                    path.write_text("original selected input\n")

    def test_symlink_project_subtree_cannot_hide_selected_inputs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(root)\n")
            project = root / "tests/integration/explicit"
            project.mkdir(parents=True)
            (project / "CMakeLists.txt").write_text("project(selected)\n")
            external = root / "outside"
            external.mkdir()
            (external / "template.in").write_text("external input\n")
            (project / "linked").symlink_to(external,
                                            target_is_directory=True)
            fixture = {"assembly": str(root / "tools/configure/assembly.toml"),
                       "project": str(project), "inputs": [],
                       "resolved": {"source_dependencies": []}}
            with self.assertRaisesRegex(EvidenceError, "symlink"):
                gate.source_inputs(root, [fixture])

class FixturePipeline(unittest.TestCase):
    def setUp(self):
        self.output = Path(self.enterContext(tempfile.TemporaryDirectory())) / "build"
        self.paths = [USB, USB.with_name("stm32-ve.toml"), USB.with_name("stm32-ve-remote.toml")]
        fixtures = [dict(project=str(p.parent), assembly=str(p)) for p in self.paths]
        patch = unittest.mock.patch
        self.enterContext(patch.dict(os.environ, {"PATH": os.environ["PATH"]}, clear=True))
        for owner, name, value in [
                (gate, "validate_fixtures", fixtures),
                (gate, "source_inputs", []),
                (gate, "dependency_paths", []),
                (gate.source_identity, "observe_git_source", {}),
                (gate.arch_compile, "tools", {"gcc": sys.executable}),
                (gate.shutil, "which", sys.executable)]:
            self.enterContext(patch.object(owner, name, return_value=value))
        self.second_build = threading.Event()
        self.auditing = threading.Event()
        self.budgets = []
        self.builds = []
        self.overlap = False
        self.failure = ""
        self.enterContext(patch.object(gate.Recorder, "execute", self.execute))
        self.enterContext(patch.object(gate, "inspect", self.inspect))

    def execute(self, argv, label):
        if "--build" in argv:
            self.budgets.append(int(argv[-1]))
            self.builds.append(argv[2])
            if len(self.builds) == 2:
                self.second_build.set()
                self.auditing.wait(5)
                if self.failure == "build":
                    raise EvidenceError("compiler failed")
        return ""

    def inspect(self, build, fixture, compiler, *, root):
        if fixture["assembly"] == str(USB):
            self.auditing.set()
            if self.wait_for_overlap:
                self.second_build.wait(5)
            self.overlap = self.second_build.is_set()
            if self.failure == "audit":
                raise EvidenceError("budget failed")
        return dict(status="passed", artifacts={})

    def matrix(self, parallel=2, **options):
        self.wait_for_overlap = parallel > 1 and not options.get("serial_audit")
        status = gate.run(ROOT, self.paths, "test", self.output, parallel=parallel, **options)
        report = json.loads((self.output / "report.json").read_bytes())
        self.assertEqual(status, int(report["status"] != "passed"))
        return report

    def test_audit_overlaps_only_an_independent_build_within_budget(self):
        report = self.matrix()
        self.assertTrue(self.overlap)
        self.assertEqual(self.budgets, [1, 1, 1])
        self.assertEqual(len(set(self.builds)), 3)
        self.assertEqual(report["status"], "passed")
        self.assertEqual([row["assembly"]["path"] for row in report["fixtures"]],
                         [str(path) for path in self.paths])

    def test_one_slot_runs_serially(self):
        report = self.matrix(1)
        self.assertFalse(self.overlap)
        self.assertEqual(self.budgets, [1, 1, 1])
        self.assertEqual(report["status"], "passed")

    def test_serial_control_with_same_total_budget(self):
        report = self.matrix(serial_audit=True)
        self.assertFalse(self.overlap)
        self.assertEqual(self.budgets, [2, 2, 2])
        self.assertFalse(report["overlap_audit"])
        self.assertEqual(report["status"], "passed")
        for row in report["fixtures"]:
            for key in ("build_ms", "audit_ms", "audit_wait_ms"):
                self.assertGreaterEqual(row[key], 0)

    def test_failed_audit_does_not_dispatch_a_third_build(self):
        self.failure = "audit"
        report = self.matrix()
        self.assertTrue(self.overlap)
        self.assertEqual(len(self.builds), 2)
        self.assertEqual(report["status"], "failed")
        self.assertIn("budget failed", report["error"])

    def test_failed_second_build_keeps_first_audit(self):
        self.failure = "build"
        report = self.matrix()
        self.assertTrue(self.overlap)
        self.assertEqual(len(self.builds), 2)
        self.assertEqual(report["status"], "failed")
        self.assertIn("compiler failed", report["error"])
        self.assertEqual([row["assembly"]["path"] for row in report["fixtures"]],
                         [str(self.paths[0])])


class ActualCommandRecording(unittest.TestCase):
    def test_nonzero_real_tool_is_not_a_pass(self):
        with tempfile.TemporaryDirectory() as directory:
            recorder = gate.Recorder(Path(directory), ROOT)
            with self.assertRaisesRegex(EvidenceError, "exit 7"):
                recorder.execute([sys.executable, "-c",
                                  "import sys; print('raw failure'); sys.exit(7)"],
                                 "failed-tool")
            self.assertEqual(recorder.commands[0]["returncode"], 7)
            log = Path(recorder.commands[0]["stdout"]["path"])
            self.assertEqual(log.read_bytes(), b"raw failure\n")

    def test_missing_tool_keeps_failed_command_record(self):
        with tempfile.TemporaryDirectory() as directory:
            recorder = gate.Recorder(Path(directory), ROOT)
            with self.assertRaises(EvidenceError):
                recorder.execute([str(Path(directory) / "missing")], "missing-tool")
            self.assertIsNone(recorder.commands[0]["returncode"])
            self.assertIn("error", recorder.commands[0])

    def test_timeout_retains_actual_output_and_terminates(self):
        with tempfile.TemporaryDirectory() as directory:
            recorder = gate.Recorder(Path(directory), ROOT, timeout=0.1)
            with self.assertRaisesRegex(EvidenceError, "timed out"):
                recorder.execute([sys.executable, "-u", "-c",
                                  "import time; print('started'); time.sleep(5)"],
                                 "timeout-tool")
            self.assertEqual(Path(recorder.commands[0]["stdout"]["path"]).read_bytes(),
                             b"started\n")
            self.assertNotEqual(recorder.commands[0]["returncode"], 0)

    def test_unreaped_command_keeps_failed_withdrawal_and_raw_records(self):
        with tempfile.TemporaryDirectory() as directory, \
                unittest.mock.patch.object(gate.subprocess, "Popen") as spawn, \
                unittest.mock.patch("tools.evidence.common.os.killpg"):
            child = spawn.return_value
            child.pid = 1234567
            child.returncode = None
            child.wait.side_effect = gate.subprocess.TimeoutExpired(
                ["unreaped-tool"], 10)
            recorder = gate.Recorder(Path(directory), ROOT, timeout=0.1)
            with self.assertRaisesRegex(EvidenceError,
                                        "withdrawal did not complete"):
                recorder.execute(["unreaped-tool"], "unreaped")
            record = recorder.commands[0]
            self.assertIsNone(record["returncode"])
            self.assertFalse(record["withdrawal_complete"])
            self.assertIn("timed out", record["error"])
            self.assertIn("ended_at", record)
            self.assertTrue(Path(record["stdout"]["path"]).is_file())
            self.assertTrue(Path(record["stderr"]["path"]).is_file())

    def test_command_environment_does_not_inherit_test_filters(self):
        with tempfile.TemporaryDirectory() as directory:
            with unittest.mock.patch.dict(os.environ, {"GTEST_FILTER": "nothing", "CTEST_PARALLEL_LEVEL": "9"}):
                recorder = gate.Recorder(Path(directory), ROOT)
            output = recorder.execute([sys.executable, "-c",
                "import os; print(int(any(k.startswith(('GTEST_', 'CTEST_')) for k in os.environ)))"],
                "environment")
            self.assertEqual(output.strip(), "0")

    def test_successful_parent_cannot_leave_artifact_writer_running(self):
        with tempfile.TemporaryDirectory() as directory:
            recorder = gate.Recorder(Path(directory), ROOT)
            try:
                with self.assertRaisesRegex(EvidenceError, "background"):
                    recorder.execute([sys.executable, "-u", "-c",
                        "import subprocess,sys; p=subprocess.Popen([sys.executable,'-c','import time; time.sleep(5)']); print(p.pid)"],
                        "background-writer")
            finally:
                log = Path(recorder.commands[0]["stdout"]["path"])
                if log.read_text().strip():
                    try:
                        os.kill(int(log.read_text().strip()), signal.SIGKILL)
                    except ProcessLookupError:
                        # The recorder may already have withdrawn this child.
                        # Other cleanup errors must still fail the test.
                        pass


class OutputAdmission(unittest.TestCase):
    def test_alternate_source_root_cannot_qualify_current_tool_code(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory) / "other-source"
            root.mkdir()
            output = Path(directory) / "audit"
            self.assertEqual(gate.run(root, [], "unused", output), 1)
            self.assertIn("tool source", json.loads(
                (output / "report.json").read_text())["error"])

    def test_shared_job_budget_helper_is_a_snapshotted_input(self):
        from tools.dev import process
        inputs = {row["path"] for row in gate.source_inputs(ROOT, [])}
        self.assertIn(str(Path(process.__file__).resolve()), inputs)

    def test_imported_compiler_identity_helper_is_a_snapshotted_input(self):
        inputs = gate.source_inputs(ROOT, [])
        self.assertIn(str(Path(gate.arch_compile.__file__).resolve()),
                      {item["path"] for item in inputs})

    def test_new_source_file_cannot_escape_snapshot_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(test)\n")
            original = gate.source_inputs(root, [])
            source = root / "io/src/new.c"
            source.parent.mkdir(parents=True)
            source.write_text("void new_source(void) {}\n")
            with self.assertRaisesRegex(EvidenceError, "snapshot"):
                gate.verify_snapshot(root, [], original)

    def test_shared_driver_bytes_are_in_the_independent_source_snapshot(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(test)\n")
            for suffix in (".c", ".h"):
                with self.subTest(suffix=suffix):
                    source = root / ("drivers/i2c/reviewed_ip/driver" + suffix)
                    source.parent.mkdir(parents=True, exist_ok=True)
                    source.write_text("/* Reviewed driver bytes. */\n")
                    original = gate.source_inputs(root, [])
                    source.write_text("/* Changed during observation. */\n")
                    with self.assertRaisesRegex(EvidenceError, "input changed"):
                        gate.verify_inputs(original)
                    with self.assertRaisesRegex(EvidenceError, "snapshot"):
                        gate.verify_snapshot(root, [], original)

    def test_platform_changes_cannot_escape_snapshot_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(test)\n")
            for name in ("platform/clock_domain/src/clock_domain.c", "integrations/Power.cmake"):
                with self.subTest(name=name):
                    original = gate.source_inputs(root, [])
                    source = root / name
                    source.parent.mkdir(parents=True)
                    source.write_text("# Added during observation.\n" if name.endswith(".cmake")
                                      else "/* Added during observation. */\n")
                    with self.assertRaisesRegex(EvidenceError, "snapshot"):
                        gate.verify_snapshot(root, [], original)

    def test_new_driver_cannot_escape_independent_snapshot_verification(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "CMakeLists.txt").write_text("project(test)\n")
            original = gate.source_inputs(root, [])
            source = root / "drivers/i2c/reviewed_ip/new_driver.c"
            source.parent.mkdir(parents=True)
            source.write_text("/* New source after observation. */\n")
            with self.assertRaisesRegex(EvidenceError, "snapshot"):
                gate.verify_snapshot(root, [], original)

    def test_existing_output_is_not_fresh_execution(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "output"
            path.mkdir()
            (path / "old-positive.json").write_text('{"status":"passed"}\n')
            with self.assertRaisesRegex(EvidenceError, "fresh"):
                gate.fresh_output(path, ROOT)

    def test_symlink_output_cannot_overwrite_other_evidence(self):
        with tempfile.TemporaryDirectory() as directory:
            base = Path(directory)
            (base / "protected").mkdir()
            (base / "output").symlink_to(base / "protected", target_is_directory=True)
            with self.assertRaisesRegex(EvidenceError, "symlink"):
                gate.fresh_output(base / "output", ROOT)

    def test_output_cannot_live_inside_an_authored_fixture(self):
        with self.assertRaisesRegex(EvidenceError, "source"):
            gate.fresh_output(USB.parent / "generated-audit", ROOT)

    def test_stale_source_identity_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "source.c"
            path.write_text("old\n")
            identities = [gate.arch_compile.digest(path)]
            path.write_text("new\n")
            with self.assertRaisesRegex(EvidenceError, "changed"):
                gate.verify_inputs(identities)

    def test_wrong_built_configuration_is_rejected(self):
        with self.assertRaisesRegex(EvidenceError, "configuration"):
            gate.require_configuration({"configuration_sha256": "a", "soc_family": "stm32f4"},
                                       {"configuration_sha256": "b", "soc_family": "stm32f4"})

    def test_wrong_built_family_is_rejected_even_if_hash_is_claimed_equal(self):
        with self.assertRaisesRegex(EvidenceError, "family"):
            gate.require_configuration({"configuration_sha256": "a", "soc_family": "stm32f4"},
                                       {"configuration_sha256": "a", "soc_family": "gd32f470"})

    def test_budget_failure_is_never_admitted(self):
        with self.assertRaisesRegex(EvidenceError, "budget"):
            gate.require_budget({"status": "failed", "violations": [{"metric": "ram.sram"}]})

    def test_positive_status_with_violations_is_not_a_budget_pass(self):
        with self.assertRaisesRegex(EvidenceError, "budget"):
            gate.require_budget({"status": "passed", "violations": ["overflow"]})

    def test_ninja_dependency_report_requires_actual_valid_objects(self):
        with self.assertRaisesRegex(EvidenceError, "dependencies"):
            gate.dependency_paths("", ROOT)
        with self.assertRaisesRegex(EvidenceError, "stale"):
            gate.dependency_paths("a.o: #deps 1, deps mtime 1 (STALE)\n    file.h\n", ROOT)

    def test_empty_retention_rejects_retained_concrete_provider(self):
        elf = unittest.mock.Mock()
        elf.defined_symbols = [{"name": "nx_any_uart_ops"}]
        with unittest.mock.patch.object(gate.retention, "source_contracts", return_value=(
                {}, {}, {"nx_any_uart_ops": {}}, [])):
            with self.assertRaisesRegex(EvidenceError, "unselected"):
                gate.empty_retention(elf, "", {"controllers": [], "devices": []})


class EmptySourceInputs(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        (self.root / "CMakeLists.txt").write_text("project(test)\n")
        self.source = self.root / "io/src/empty.c"
        self.source.parent.mkdir(parents=True)
        self.source.write_bytes(b"")

    def test_empty_source_and_header_remain_in_the_input_closure(self):
        header = self.source.with_suffix(".h")
        header.write_bytes(b"")
        inputs = gate.source_inputs(self.root, [])
        for path in (self.source, header):
            identity = next(item for item in inputs if item["path"] == str(path))
            self.assertEqual(identity["bytes"], 0)
            self.assertEqual(identity["sha256"], hashlib.sha256(b"").hexdigest())
        gate.verify_inputs(inputs)
        gate.verify_snapshot(self.root, [], inputs)

    def test_empty_locked_vendor_source_is_not_dropped(self):
        vendor = self.root / "vendors/locked/component.h"
        vendor.parent.mkdir(parents=True)
        vendor.write_bytes(b"")
        fixture = {"assembly": str(self.root / "tests/integration/fixture/a.toml"),
                   "resolved": {"source_dependencies": [
                       {"path": "vendors/locked"}]}, "inputs": []}
        inputs = gate.source_inputs(self.root, [fixture])
        self.assertIn(str(vendor), {item["path"] for item in inputs})
        gate.verify_snapshot(self.root, [fixture], inputs)

    def test_empty_source_content_change_is_rejected(self):
        inputs = gate.source_inputs(self.root, [])
        self.source.write_text("void changed(void) {}\n")
        with self.assertRaisesRegex(EvidenceError, "changed"):
            gate.verify_inputs(inputs)
        with self.assertRaisesRegex(EvidenceError, "snapshot"):
            gate.verify_snapshot(self.root, [], inputs)

    def test_removed_empty_source_is_not_an_unchanged_snapshot(self):
        inputs = gate.source_inputs(self.root, [])
        self.source.unlink()
        with self.assertRaisesRegex(EvidenceError, "snapshot"):
            gate.verify_snapshot(self.root, [], inputs)

    def test_declared_missing_input_is_still_rejected(self):
        self.source.unlink()
        fixture = {"assembly": str(self.root / "tests/integration/fixture/a.toml"),
                   "resolved": {"source_dependencies": []},
                   "inputs": [{"path": str(self.source)}]}
        with self.assertRaisesRegex(EvidenceError, "missing"):
            gate.source_inputs(self.root, [fixture])

    def test_symlink_cannot_substitute_for_an_empty_input(self):
        inputs = gate.source_inputs(self.root, [])
        target = self.root / "other-empty.c"
        target.write_bytes(b"")
        self.source.unlink()
        self.source.symlink_to(target)
        with self.assertRaisesRegex(EvidenceError, "symlink|changed"):
            gate.verify_inputs(inputs)
        with self.assertRaisesRegex(EvidenceError, "symlink"):
            gate.verify_snapshot(self.root, [], inputs)

    def test_actual_empty_compiler_dependency_remains_recorded(self):
        text = f"source.o: #deps 1, deps mtime 1 (VALID)\n    {self.source}\n"
        self.assertEqual(gate.dependency_paths(text, self.root), [self.source])

    def test_missing_compiler_dependency_is_still_rejected(self):
        missing = self.root / "missing.h"
        text = f"source.o: #deps 1, deps mtime 1 (VALID)\n    {missing}\n"
        with self.assertRaisesRegex(EvidenceError, "missing"):
            gate.dependency_paths(text, self.root)

    def test_symlink_compiler_dependency_is_still_rejected(self):
        target = self.root / "target.h"
        target.write_bytes(b"")
        alias = self.root / "alias.h"
        alias.symlink_to(target)
        text = f"source.o: #deps 1, deps mtime 1 (VALID)\n    {alias}\n"
        with self.assertRaisesRegex(EvidenceError, "symlink"):
            gate.dependency_paths(text, self.root)

    def test_empty_firmware_artifact_is_still_rejected(self):
        with self.assertRaisesRegex(EvidenceError, "missing or empty"):
            gate.one([self.source], "firmware ELF")


if __name__ == "__main__":
    unittest.main()
