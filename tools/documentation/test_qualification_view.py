"""Offline qualification views cannot turn declarations into execution."""
from copy import deepcopy
import hashlib
import io
import json
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch

from tools.documentation import qualification_view as view
from tools.maintenance import consumer_profiles as profiles


class QualificationViewTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        folder = Path(temporary.name)
        self.manifest = folder / "source-sdk-manifest.json"
        self.report = folder / "verification.json"
        self.archive = folder / "new-location.tar.gz"
        self.source = {"commit": "a" * 40, "tree": "b" * 40, "dirty": False}
        profile = {"host_support": True, "packages": list(profiles.FULL_CONSUMER_PACKAGES)}
        identity = {"source_revision": self.source["commit"], "source_tree": self.source["tree"],
                    "profile": profile}
        files = {"main.c": "c" * 64}
        self.sdk = dict(identity, kind="nexus-installed-source-sdk", schema=3, publishable=True,
                        source_dirty=False, files_sha256=files, snapshot_sha256=view.canonical_digest(files))
        self.data = dict(identity, kind="source_sdk_consumer_verification", schema_version=1,
                         consumer_policy=profiles.CONSUMER_POLICY,
                         status="passed", scope="full-consumers", physical_status="not_executed")
        self.write()

    def write(self):
        raw = json.dumps(self.sdk).encode()
        self.manifest.write_bytes(raw)
        with tarfile.open(self.archive, "w:gz") as archive:
            item = tarfile.TarInfo("old-prefix/share/nexus/src/.nexus-source-sdk.json")
            item.size = len(raw)
            archive.addfile(item, io.BytesIO(raw))
        for key, path in (("manifest", self.manifest), ("archive", self.archive)):
            self.data[key] = {"path": "/gone/host/" + path.name, "size": path.stat().st_size,
                              "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
        self.report.write_text(json.dumps(self.data))
        self.sha = hashlib.sha256(self.report.read_bytes()).hexdigest()

    def load(self):
        return view.bound_sdk(self.source, self.report, self.sha, self.manifest, None)

    def test_relocated_inputs_and_exact_bytes(self):
        self.assertEqual(self.load(), (self.data, self.sdk))
        for path in (self.archive, self.manifest, self.report):
            original = path.read_bytes()
            path.write_bytes(original + b" ")
            with self.subTest(path=path), self.assertRaises(ValueError):
                self.load()
            path.write_bytes(original)

    def test_stale_or_unqualified_report(self):
        for field, value in (("source_revision", "d" * 40), ("source_tree", "e" * 40),
                             ("status", "not_executed"), ("scope", "selected-consumers"),
                             ("consumer_policy", "obsolete"),
                             ("physical_status", "passed"), ("schema_version", True)):
            with self.subTest(field=field), patch.dict(self.data, {field: value}):
                self.write()
                with self.assertRaises(ValueError):
                    self.load()

    def test_mismatched_identity_or_partial_manifest(self):
        for field, value in (("source_revision", "d" * 40), ("source_dirty", True),
                             ("publishable", False), ("snapshot_sha256", "0" * 64),
                             ("files_sha256", {})):
            with self.subTest(field=field), patch.dict(self.sdk, {field: value}):
                self.write()
                with self.assertRaises(ValueError):
                    self.load()

    def test_runtime_requires_a_real_consumer_execution(self):
        def command(phase, *args):
            return dict(consumer_index=1, phase_index=phase, argv=list(args), exit_code=0,
                        child_returncode=0, outcome="completed", withdrawal_complete=True,
                        started_ns=1, finished_ns=2, log=f"command-01-{phase:02}.log",
                        receipt=f"command-01-{phase:02}.attempts/run/receipt.json")

        commands = [command(0, "git", "init"), command(1, "cmake", "-S"),
                    command(2, "cmake", "--build"), command(3, "/tmp/installed_c"),
                    command(4, "/tmp/installed_cpp")]
        profiles.check_commands(commands, {"installed_c", "installed_cpp"})
        for index, key, value in ((0, "exit_code", False), (1, "child_returncode", 1),
                                  (2, "outcome", "timeout"), (3, "argv", ["not_executed"]),
                                  (4, "argv", ["/tmp/installed_cpp.fake"]), (4, "phase_index", 0),
                                  (2, "withdrawal_complete", False)):
            broken = deepcopy(commands)
            broken[index][key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                profiles.check_commands(broken, {"installed_c", "installed_cpp"})

    def test_arm_selection_requires_the_exact_assembly(self):
        spec = next(s for s in profiles.SELECTED_CONSUMERS if profiles.selected_domain(s) == "arm-provider")
        path = spec[1]
        sdk = {"profile": self.data["profile"], "files_sha256": {path: "6" * 64}}
        prefix = "/old/relocated sdk"
        root = prefix + "/share/nexus/src"
        name = profiles.consumer_name("selected", spec)
        source = "/old/" + name + " source"
        build = "/old/" + name + " build"
        elf = build + "/bin/installed_selected.elf"
        retention = build + "/provider-retention.json"
        image = {"name": spec[0], "resolved": {"sha256": "7" * 64, "path": build + "/nexus/generated/resolved.json"},
                 "resources": {"sha256": "4" * 64}, "artifacts": {"elf": {"sha256": "8" * 64, "path": elf}},
                 "retention": {"sha256": "5" * 64, "path": retention}, "assembly": root + "/" + path}
        consumer = {"consumer_index": 1, "name": name, "status": "passed", "selected_image": image}
        report = dict(self.data, prefix=prefix, consumers=[consumer], selected_images=[image],
                      service_images=[], eeprom_images=[], manifest={"sha256": "9" * 64}, commands=[])
        verify = ["python", "-B", root + "/cmake/package/package_source_sdk.py", "--verify", root]
        retain = ["python", "-B", root + "/tools/measurement/retention.py", "--elf", elf,
                  "--output", retention]
        configure = ["cmake", "-S", source, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
                     "-DNexus_DIR=" + prefix + "/lib/cmake/Nexus", "-DNEXUS_BUILD_TESTS=OFF",
                     "-DNEXUS_BUILD_WORKLOAD=OFF", "-DNEXUS_ASSEMBLY_FILE=" + image["assembly"],
                     "-DNEXUS_EXPECTED_SOURCE_REVISION=" + self.source["commit"],
                     "-DCMAKE_TOOLCHAIN_FILE=" + root + "/cmake/toolchains/arm-gcc.cmake"]
        compile_command = ["cmake", "--build", build, "--parallel", "1", "--target", "installed_selected"]
        for index, phase, program in [
            (0, 0, verify), (0, 1, verify), (1, 0, ["git", "init", "--quiet", source]),
            (1, 1, configure), (1, 2, compile_command), (1, 3, retain), (0, 6, verify),
        ]:
            stamp = f"command-{index:02}-{phase:02}"
            report["commands"].append(dict(consumer_index=index, phase_index=phase, argv=program,
                                           exit_code=0, child_returncode=0, withdrawal_complete=True,
                                           outcome="completed", log=stamp + ".log", started_ns=1, finished_ns=2,
                                           receipt=stamp + ".attempts/run/receipt.json"))
        with patch.object(profiles, "consumer_plan", return_value=[("selected", spec)]):
            self.assertEqual(profiles.consumer_rows(report, sdk)[0]["scope"], "arm_linked")
            for command, key, value in [
                (3, "log", "command-02-01.log"), (4, "receipt", "command-02-02.attempts/run/receipt.json"),
                (2, "argv", ["git", "init", "--quiet", "/other"]),
                (3, "argv", configure[:2] + ["/other"] + configure[3:]),
                (3, "argv", configure[:4] + ["/other"] + configure[5:]),
                (3, "argv", configure + ["-DNEXUS_ASSEMBLY_FILE=/other"]),
                (3, "argv", [arg.replace(path, "missing.toml") for arg in configure]),
                (4, "argv", compile_command[:2] + ["/other"] + compile_command[3:]),
                (4, "argv", compile_command[:-1] + ["installed_services"]),
            ]:
                with self.subTest(command=command, value=value), patch.dict(report["commands"][command], {key: value}):
                    with self.assertRaises(ValueError):
                        profiles.consumer_rows(report, sdk)
            for field, value in (("assembly", "/wrong.toml"), ("status", "not_executed"),
                                 ("runtime_executed", True), ("physical_status", "passed")):
                with self.subTest(field=field), patch.dict(image, {field: value}):
                    with self.assertRaises(ValueError):
                        profiles.consumer_rows(report, sdk)
            retain[4] = "/wrong.elf"
            with self.assertRaises(ValueError):
                profiles.consumer_rows(report, sdk)
            report["commands"].pop(-2)
            report["commands"][-1]["phase_index"] -= 1
            with self.assertRaises(ValueError):
                profiles.consumer_rows(report, sdk)

    def test_portable_bilingual_views_escape_text(self):
        data = {"source": self.source, "labels": view.LABELS, "consumers": [],
                "declarations": [{"family": "reference", "controller": "<sensor>", "kind": "port",
                                  "mode": "unselected", "routes": [], "boards": [], "fixtures": [],
                                  "exports": []}], "schemas": {}, "public_headers": {}, "evidence_sha256": {}}
        for lang, scope in (("zh_CN", "未执行"), ("en", "Not executed")):
            page = view.render(data, lang)
            self.assertIn(scope, page)
            self.assertIn("&lt;sensor&gt;", page)
            self.assertNotIn("<sensor>", page)
            self.assertIn('href="qualification.json"', page)

    def test_declarations_only_list_exact_fixture_matches(self):
        rows = [{"fixtures": ["a/main.toml", "b/main.toml"]}, {"fixtures": ["c/main.toml"]}]
        consumers = [{"assembly": None, "name": "base"}, {"assembly": "b/main.toml", "name": "case"}]
        self.assertEqual(view.fixture_consumers(rows, consumers), [
            {"fixtures": ["a/main.toml", "b/main.toml"], "sdk_consumers": ["case"]},
            {"fixtures": ["c/main.toml"], "sdk_consumers": []},
        ])

    def test_service_retention_depends_on_provider_ownership(self):
        services = [spec for kind, spec in profiles.consumer_plan(profiles.FULL_CONSUMER_PACKAGES)
                    if kind == "services"]
        for service in services:
            with self.subTest(name=service.name):
                if service.scenario in {"common_components", "smart_components",
                                        "foc_control", "motor_control"}:
                    self.assertIs(profiles.service_requires_retention(service), False)
                    self.assertIs(profiles.service_requires_retention(service, []), False)
                    with self.assertRaisesRegex(ValueError, "Unexpected controllers"):
                        profiles.service_requires_retention(service, [{"kind": "uart"}])
                else:
                    required = service.arm and service.scenario not in {
                        "image_window", "mcuboot_control"}
                    self.assertIs(profiles.service_requires_retention(service), required)
                    self.assertIs(profiles.service_requires_retention(service, []), required)
