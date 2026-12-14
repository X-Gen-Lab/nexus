"""Verify actual per-image Ninja closures and ARM objects in consumer builds."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.evidence.common import EvidenceError, file_identity
from tools.evidence.identity import canonical_digest
from tools.measurement import artifacts, build_profile


ROOT = Path(__file__).resolve().parents[3]
TOOLCHAIN = ROOT / "cmake/toolchains/arm-gcc.cmake"


class ArmAttributeTests(unittest.TestCase):
    tags = {"Tag_CPU_arch": "v7E-M", "Tag_ABI_enum_size": "small",
            "Tag_ABI_VFP_args": "VFP registers"}
    report = (b"  Tag_CPU_arch: v7E-M\n  Tag_ABI_enum_size: small\n"
              b"  Tag_ABI_VFP_args: VFP registers\n")

    def test_readelf_line_endings_preserve_single_and_batched_attributes(self):
        for newline in (b"\n", b"\r\n"):
            for paths, output, expected in (
                    (["c.o"], self.report, [self.tags]),
                    (["c.o", "asm.o"], b"File: c.o\n" + self.report +
                     b"\nFile: asm.o\n  Tag_CPU_arch: v7E-M\n",
                     [self.tags, {"Tag_CPU_arch": "v7E-M"}])):
                with self.subTest(newline=newline, paths=paths), patch.object(
                        build_profile, "run_adapter", return_value=output.replace(b"\n", newline)):
                    self.assertEqual(build_profile.attributes("readelf", paths), expected)

    def test_non_lto_c_object_requires_exact_attributes(self):
        entry = {"command": "gcc -c c.c", "directory": str(ROOT), "file": "c.c"}
        profile = {"cpu": {"compile_options": []},
                   "languages": {"C": {"argv": ["gcc"], "attributes": self.tags}}}
        for output in (b"", b"malformed", b"  Tag_CPU_arch: v7E-M\r\n",
                       self.report.replace(b"small", b"small "),
                       self.report.replace(b"small", b"int"),
                       self.report.replace(b"VFP registers", b"Base AAPCS")):
            with self.subTest(output=output), patch.object(
                    build_profile, "run_adapter", return_value=output):
                tags, = build_profile.attributes("readelf", ["c.o"])
                with self.assertRaisesRegex(EvidenceError, "Object ABI differs"):
                    artifacts.compilation(entry, "C", profile, tags, ["c.c"])

    def test_windows_ninja_driver_must_match_without_rewriting_the_receipt(self):
        command = r'"C:\ARM Tools\gcc.exe" -mcpu=cortex-m4 -c c.c'
        entry = {"command": command, "directory": str(ROOT), "file": "c.c"}
        profile = {"cpu": {"compile_options": ["-mcpu=cortex-m4"]},
                   "languages": {"C": {"argv": ["C:/ARM Tools/gcc.exe"],
                                       "attributes": self.tags}}}
        with patch.object(sys, "platform", "win32"):
            unit = artifacts.compilation(entry, "C", profile, self.tags, ["c.c"])
            self.assertEqual(unit["command"], command)
            entry["command"] = command.replace("gcc.exe", "other.exe")
            with self.assertRaisesRegex(EvidenceError, "Object driver differs"):
                artifacts.compilation(entry, "C", profile, self.tags, ["c.c"])


class ImageContractTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="Nexus image graph ")
        self.addCleanup(self.temporary.cleanup)
        self.source = Path(self.temporary.name) / "source with spaces"
        self.source.mkdir()
        self.build = self.source.parent / "build with spaces"

    def command(self, *arguments, success=True):
        result = subprocess.run(arguments, text=True, capture_output=True, timeout=180)
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def configure(self, source, build, *options):
        self.command("cmake", "-S", source, "-B", build, "-G", "Ninja",
                     f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}", *options)

    def compile(self, target, *, success=True):
        return self.command("cmake", "--build", self.build, "--target", target,
                            "--parallel", "2", success=success)

    def project(self, *, named=False, extra=""):
        assembly = self.source / "assembly.toml"
        template = ROOT / "tools/configure/assemblies/qiming-baremetal-empty.toml"
        assembly.write_bytes(template.read_bytes())
        name = "NAME vehicle " if named else ""
        platform = " PLATFORM vehicle" if named else ""
        (self.source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\n'
            'project(images LANGUAGES C ASM)\n'
            f'find_package(Nexus CONFIG REQUIRED PATHS "{ROOT.as_posix()}/cmake" '
            'NO_DEFAULT_PATH)\n'
            f'nexus_add_platform({name}ASSEMBLY "{assembly.as_posix()}")\n'
            'add_library(unselected STATIC EXCLUDE_FROM_ALL shared.c)\n'
            'add_subdirectory(alpha)\nadd_subdirectory(beta)\n' + extra)
        (self.source / "private.h").write_text("#define OFFSET 0\n")
        (self.source / "shared.c").write_text(
            '#include "private.h"\n#include "nexus_bindings.h"\n'
            'int main(void) { return nx_platform_start().primary == NX_SUCCESS '
            '? OFFSET : VARIANT; }\n')
        for name, variant in (("alpha", 1), ("beta", 2)):
            directory = self.source / name
            directory.mkdir()
            (directory / "CMakeLists.txt").write_text(
                f'nexus_add_firmware({name}{platform} SOURCES ../shared.c)\n'
                f'target_compile_definitions({name} PRIVATE VARIANT={variant})\n')
        self.configure(self.source, self.build)

    def manifest(self, target):
        path = self.build / target / "bin" / (target + ".manifest.json")
        self.assertTrue(path.is_file(), path)
        record = json.loads(path.read_text())
        self.assertEqual(record["target"], target)
        self.assertEqual(record["physical_status"], "not_executed")
        for key, suffix in (("elf", ".elf"), ("binary", ".bin"), ("map", ".map"),
                            ("resources", ".resources.json")):
            artifact = path.parent / (target + suffix)
            self.assertEqual(record["artifacts"][key]["path"], str(artifact))
            self.assertEqual(record["artifacts"][key]["sha256"],
                             hashlib.sha256(artifact.read_bytes()).hexdigest())
        self.assertEqual(len(record["image_sha256"]), 64)
        return record

    def test_provenance_follows_only_the_requested_target_and_checks_no_op_bytes(self):
        from tools.dev import process, provenance
        from tools.evidence.common import EvidenceError

        self.project(named=True)
        self.compile("beta")
        unselected = self.build / "beta/bin/beta.bin"
        unselected.write_bytes(b"stale sibling")

        def capture():
            argv = ["cmake", "--build", str(self.build), "--target", "alpha", "--parallel", "2"]
            result = process.run(argv, cwd=ROOT, env=os.environ.copy(),
                                 log=self.build / "alpha.log", stage="test")
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            return provenance.capture(ROOT, self.build, result.receipt_path,
                                      action="build", expected_command=argv, expected_cwd=ROOT)

        observed = capture()
        self.assertEqual({Path(item["path"]).name for item in observed["artifacts"]},
                         {"alpha.elf", "alpha.bin", "alpha.map", "alpha.resources.json",
                          "alpha.manifest.json"})
        self.assertEqual(observed["configuration"], self.manifest("alpha")["resolved"])
        observed = capture()
        self.assertEqual(provenance.verify_provenance(observed)["status"], "identities_verified")
        (self.build / "alpha/bin/alpha.bin").write_bytes(b"wrong image")
        with self.assertRaises(EvidenceError):
            capture()

    def test_f1_pad_ownership_only_needs_public_gpio_for_signal_consumers(self):
        public = {ROOT / "io/src/api/gpio.c", ROOT / "io/src/api/pin_state.c"}
        for fixture, expected in (("stm32f1_buses", set()),
                                  ("stm32f1_pma_device", public)):
            with self.subTest(fixture=fixture):
                source = ROOT / "tests/integration/assemblies" / fixture
                build = self.build / fixture
                self.configure(source, build, f"-DNEXUS_SOURCE_ROOT={ROOT}")
                self.command("cmake", "--build", build, "--parallel", "2")
                manifest, = (build / "bin").glob("*.manifest.json")
                graph = json.loads(manifest.read_bytes())["graph"]
                sources = {Path(unit["source"]) for unit in graph["compilations"]}
                self.assertIn(ROOT / "soc/stm32/stm32f1/drivers/gpio/gpio.c", sources)
                self.assertEqual(public & sources, expected)

    def test_default_image_has_only_built_compile_contexts(self):
        self.project()
        self.compile("alpha")
        record = self.manifest("alpha")
        self.assertFalse((self.build / "beta/bin/beta.elf").exists())
        graph = record["graph"]
        self.assertIn("alpha_nexus_startup", graph["targets"])
        self.assertNotIn("unselected", graph["targets"])
        self.assertNotIn("beta", graph["targets"])
        self.assertIn("nexus_platform", graph["targets"])
        self.assertTrue(all(item["inputs"] for item in graph["compilations"]))
        self.assertIn(f'-o {Path("alpha/bin/alpha.elf")}', graph["link_command"])
        self.assertEqual(set(record["profile"]["languages"]), {"C", "ASM"})
        self.assertEqual(record["profile"]["backend"], "nexus-platform")
        self.assertEqual(record["profile"]["ownership"]["startup"], "provider")
        self.assertEqual(record["profile"]["abi"]["pointer_bytes"], 4)
        self.assertEqual(record["profile"]["abi"]["byte_order"], "LITTLE_ENDIAN")
        self.assertIn("nano.specs", record["profile"]["toolchain"]["runtime"])
        # Exercise CMake's absolute output paths and Ninja's CRLF dependency
        # text while keeping the binary log intact for the next build.
        database = self.build / "compile_commands.json"
        rows = json.loads(database.read_bytes())
        for row in rows:
            row["output"] = str(Path(row["directory"]) / row["output"])
        database.write_text(json.dumps(rows))
        adapter = artifacts.run_adapter

        def windows_deps(argv, *args, **kwargs):
            result = adapter(argv, *args, **kwargs)
            if "deps" in argv:
                return result.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
            return result

        with patch.object(artifacts, "run_adapter", windows_deps):
            path = self.build / "alpha/bin/alpha.manifest.json"
            self.assertEqual(artifacts.verify_manifest(path), record)
        self.assertIn("no work to do", self.compile("alpha"))
        (self.build / "alpha/bin/alpha.manifest.json").unlink()
        self.compile("alpha")
        self.manifest("alpha")

    def test_named_platform_keeps_separate_startups_and_macro_contexts(self):
        self.project(named=True)
        profiles = []
        contexts = set()
        for name, variant in (("alpha", 1), ("beta", 2)):
            self.compile(name)
            record = self.manifest(name)
            self.assertEqual(record["platform"], "vehicle")
            self.assertIn(name + "_nexus_startup", record["graph"]["targets"])
            profiles.append(record["profile"])
            units = [entry for entry in record["graph"]["compilations"]
                     if entry["source"].endswith("/shared.c")]
            self.assertEqual(len(units), 1)
            self.assertIn(f"-DVARIANT={variant}", units[0]["command"])
            self.assertIn(str(self.source / "private.h"), units[0]["inputs"])
            contexts.add(units[0]["context_sha256"])
        self.assertEqual(len(contexts), 2)
        self.assertEqual(profiles[0], profiles[1])

    def test_recheck_keeps_valid_link_identity_and_rejects_stale_sibling(self):
        self.project(named=True)
        self.compile("alpha")
        self.compile("beta")
        old = self.manifest("alpha")
        beta = self.build / "beta/bin/beta.manifest.json"
        changed = self.manifest("beta")
        changed["linked_configuration_sha256"] = "0" * 64
        changed.pop("manifest_sha256")
        changed["manifest_sha256"] = canonical_digest(changed)
        beta.write_text(json.dumps(changed))
        assembly = self.source / "assembly.toml"
        assembly.write_text(assembly.read_text().replace("65536", "65000"))
        output = self.compile("alpha")
        self.assertIn("ELF budget: passed", output)
        self.assertNotIn("Linking", output)
        self.assertNotIn("Building", output)
        current = self.manifest("alpha")
        self.assertNotEqual(current["configuration_sha256"], old["configuration_sha256"])
        self.assertEqual(current["linked_configuration_sha256"], old["configuration_sha256"])
        self.assertEqual(current["artifacts"]["elf"], old["artifacts"]["elf"])
        self.assertEqual(self.manifest("beta"), changed)
        self.assertIn("Linking", self.compile("beta"))
        repaired = self.manifest("beta")
        self.assertEqual(repaired["linked_configuration_sha256"], current["configuration_sha256"])

    def test_verifier_rejects_stale_inputs_and_a_different_sibling_elf(self):
        self.project()
        self.compile("alpha")
        self.compile("beta")
        prefix = self.build / "alpha/bin/alpha"
        alpha = prefix.with_suffix(".manifest.json")
        original = self.manifest("alpha")
        self.assertEqual(artifacts.verify_manifest(alpha), original)
        verify = [sys.executable, ROOT / "tools/measurement/artifacts.py", "--verify", alpha]
        self.assertEqual(json.loads(self.command(*verify, "--source-root", ROOT)), original)
        self.assertIn("source root", self.command(*verify, "--source-root", self.source,
                                                  success=False))
        self.command(*verify, "--native", success=False)
        elf = prefix.with_suffix(".elf")
        saved = elf.read_bytes()
        elf.write_bytes((self.build / "beta/bin/beta.elf").read_bytes())
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(alpha)
        elf.write_bytes(saved)
        assembly = self.source / "assembly.toml"
        assembly.write_text(assembly.read_text().replace("65536", "65000"))
        self.compile("beta")
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(alpha)
        self.assertNotIn("Linking", self.compile("alpha"))
        artifacts.verify_manifest(alpha)
        (self.source / "private.h").write_text("#define OFFSET 3\n")
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(alpha)

    def test_resealed_budget_requires_current_configuration_and_full_elf_measurement(self):
        self.project()
        self.compile("alpha")
        old = self.manifest("alpha")
        assembly = self.source / "assembly.toml"
        assembly.write_text(assembly.read_text().replace("65536", "65000"))
        self.assertNotIn("Linking", self.compile("alpha"))
        path = self.build / "alpha/bin/alpha.manifest.json"
        current = artifacts.verify_manifest(path)
        self.assertNotEqual(old["configuration_sha256"], current["configuration_sha256"])
        report = Path(current["artifacts"]["resources"]["path"])
        resolved = Path(current["resolved"]["path"])
        original = {p: p.read_bytes() for p in (path, report, resolved)}
        for change in ("previous configuration", "metrics", "qualification"):
            with self.subTest(change=change):
                data = json.loads(original[path])
                audit = json.loads(original[report])
                if change == "previous configuration":
                    config = json.loads(original[resolved])
                    config["configuration_sha256"] = old["configuration_sha256"]
                    resolved.write_text(json.dumps(config))
                    data["configuration_sha256"] = old["configuration_sha256"]
                    data["resolved"] = audit["resolved"] = file_identity(resolved)
                elif change == "metrics":
                    audit["metrics"] = {}
                else:
                    audit["physical_status"] = "passed"
                report.write_text(json.dumps(audit))
                data["artifacts"]["resources"] = file_identity(report)
                data.pop("manifest_sha256")
                data["manifest_sha256"] = canonical_digest(data)
                path.write_text(json.dumps(data))
                try:
                    with self.assertRaises(ValueError):
                        artifacts.verify_manifest(path)
                finally:
                    for file, content in original.items():
                        file.write_bytes(content)
        self.assertEqual(artifacts.verify_manifest(path), current)

    def test_reference_replay_needs_permission_from_the_actual_image_rule(self):
        source = ROOT / "tests/integration/providers/declarative_gd32f470/consumer"
        supplier = ROOT / "vendors/gigadevice/gd32f4xx"
        self.configure(source, self.build, f"-DNEXUS_GD32_VENDOR_ROOT={supplier}")
        self.compile("nexus_gd32_reference_consumer")
        path = self.build / "bin/nexus_gd32_reference_consumer.manifest.json"
        record = artifacts.verify_manifest(path)
        self.assertEqual(record["physical_status"], "not_executed")
        plan = self.build / "build.ninja"
        original = plan.read_bytes()
        changed = original.replace(b";--allow-reference", b"")
        self.assertNotEqual(original, changed)
        plan.write_bytes(changed)
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(path)
        plan.write_bytes(original)
        self.assertEqual(artifacts.verify_manifest(path), record)

    def test_resealed_graph_must_agree_with_this_link_and_its_generators(self):
        self.project(named=True)
        self.compile("alpha")
        self.compile("beta")
        path = self.build / "alpha/bin/alpha.manifest.json"
        original = path.read_bytes()
        sibling = self.manifest("beta")["graph"]
        for reason, change in (
                ("sibling", lambda m: m.update(graph=sibling)),
                ("object", lambda m: m["graph"]["compilations"].pop()),
                ("headers", lambda m: m["graph"].update(files={})),
                ("platform", lambda m: m.update(platform="other")),
                ("link", lambda m: m.update(linked_configuration_sha256="0" * 64))):
            with self.subTest(reason=reason):
                record = json.loads(original)
                change(record)
                record.pop("manifest_sha256")
                record["manifest_sha256"] = canonical_digest(record)
                path.write_text(json.dumps(record))
                with self.assertRaises(ValueError):
                    artifacts.verify_manifest(path)
        path.write_bytes(original)
        config = self.build / "nexus/generated/configuration_code_paths.json"
        saved = config.read_bytes()
        inputs = json.loads(saved)
        generator = self.source / "another-generator.py"
        generator.write_bytes(b"# Another generator with a different digest.\n")
        inputs["tools/configure/configure.py"] = str(generator)
        config.write_text(json.dumps(inputs))
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(path)
        config.write_bytes(saved)
        artifacts.verify_manifest(path)
        # Even matching receipts cannot vouch for a changed build command.
        plan = self.build / "build.ninja"
        stamp = plan.stat()
        before = plan.read_bytes()
        after = before.replace(b"-DVARIANT=1", b"-DVARIANT=7")
        self.assertNotEqual(before, after)
        plan.write_bytes(after)
        os.utime(plan, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(path)
        plan.write_bytes(before)
        os.utime(plan, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        artifacts.verify_manifest(path)
        receipt = self.build / "alpha/CMakeFiles/alpha.nexus-link.json"
        receipt.unlink()
        with self.assertRaises(ValueError):
            artifacts.verify_manifest(path)
        self.assertIn("Linking", self.compile("alpha"))
        artifacts.verify_manifest(path)

    def test_parallel_lto_audit_never_repairs_a_live_sibling_dependency_log(self):
        self.project(named=True)
        assembly = self.source / "assembly.toml"
        assembly.write_text(assembly.read_text().replace('"Os"', '"Os-lto"'))
        self.command("cmake", "--build", self.build, "--parallel", "2",
                     "--target", "alpha", "beta")
        for name in ("alpha", "beta"):
            profile = self.manifest(name)["profile"]
            self.assertEqual(profile["optimization"], "Os-lto")
            self.assertTrue(profile["lto"])
        # Ninja recovers an incomplete appended record by truncating the
        # file. An observer must never run recovery on the active writer.
        live = self.build / ".ninja_deps"
        partial = live.read_bytes() + bytes([32, 0, 0, 128, 11, 16])
        live.write_bytes(partial)
        _, _, deps = artifacts.ninja_records(self.build, "ninja", "alpha")
        self.assertTrue(any("alpha.dir/" in obj for obj in deps))
        self.assertEqual(live.read_bytes(), partial)

    def test_conflicting_object_cpu_abi_cannot_publish_an_image(self):
        self.project(extra='set_source_files_properties(shared.c TARGET_DIRECTORY '
                     'alpha PROPERTIES COMPILE_OPTIONS "-mcpu=cortex-m7")\n')
        result = self.compile("alpha", success=False)
        self.assertIn("ABI", result)
        self.assertFalse((self.build / "alpha/bin/alpha.manifest.json").exists())

    def test_integer_m7_assertion_path_is_independent_of_build_directory(self):
        facts = {"schema_version": 1, "clock_hz": 48000000,
                 "cpu": {"arch": "cortex-m7", "fpu": "none", "float_abi": "soft",
                         "dwt_cyccnt": True, "mpu_version": 7, "icache_line_bytes": 32,
                         "dcache_line_bytes": 32, "security": "single", "sau": False,
                         "mve": "none", "dsp": True},
                 "irq": {"priority_bits": 4, "external_count": 240}}
        (self.source / "cpu.json").write_text(json.dumps(facts))
        assembly = self.source / "runtime.toml"
        assembly.write_text('schema_version = 1\ncpu_facts = "cpu.json"\n'
                            'backend = "freertos"\noptimization = "Os"\n'
                            '[os]\nprofile = "diagnostic"\n')
        target = "nexus_os_kernel_profile"
        samples = []
        for build in (self.build, self.source.parent / "much longer output directory"):
            self.configure(ROOT / "tests/integration/kernels/os_kernel_profile", build,
                           f"-DNEXUS_RUNTIME_ASSEMBLY={assembly}")
            self.command("cmake", "--build", build, "--target", target, "--parallel", "2")
            objects = list(build.rglob("m7-integer-port/port.c.obj"))
            self.assertEqual(len(objects), 1)
            samples.append((objects[0].read_bytes(), (build / (target + ".elf")).read_bytes()))
        for item in (0, 1):
            with self.subTest(artifact=("port.c.obj", "ELF")[item]):
                self.assertNotIn(os.fsencode(self.build), samples[0][item])
                self.assertIn(b"nexus/os/freertos/m7-integer-port/port.c\0", samples[0][item])
                self.assertEqual(samples[0][item], samples[1][item])
