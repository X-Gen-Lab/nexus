"""Common configuration code is independent of unselected family packages."""
import hashlib
import os
from pathlib import Path
import py_compile
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from tools.configure import configure, dependencies
from tools.configure.providers import descriptor


class GeneratorScopeTests(unittest.TestCase):
    def generator_mirror(self, root):
        mirror = root / "generator"
        for name in dependencies.source_names("platform", None, sdk=True):
            path = mirror / name
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(configure.ROOT / name, path)
        return mirror

    def test_conditional_policy_code_changes_only_consuming_generators(self):
        source = configure.ROOT
        gpio = source / "tools/configure/assemblies/qiming-baremetal-gpio.toml"
        sdram = source / "tests/integration/assemblies/stm32f4_sdram/f479ni-sdram.toml"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            mirror = self.generator_mirror(root)
            output = root / "generated"

            def generate(assembly):
                configure.configure(assembly, output)
                codes = configure.load(output / "configuration_code_paths.json")
                identity = configure.load(output / "generator-identity.json")
                dependencies.verify(codes, identity)
                return identity["sha256"]

            with patch.object(dependencies, "ROOT", mirror):
                selected, unused = generate(sdram), generate(gpio)
                leaf = mirror / "tools/configure/policies/sdram.py"
                stamp = leaf.stat().st_mtime_ns
                original = leaf.read_bytes()
                leaf.write_bytes(original + b"\n")
                os.utime(leaf, ns=(stamp, stamp))
                self.assertEqual(generate(gpio), unused)
                with self.assertRaisesRegex(ValueError, "Loaded policy.*sdram"):
                    generate(sdram)
                self.assertFalse(output.exists())
                leaf.write_bytes(original)
                self.assertEqual(generate(sdram), selected)
                shared = mirror / "tools/configure/resource_graph.py"
                shared.write_bytes(shared.read_bytes() + b"\n")
                self.assertNotEqual(generate(sdram), selected)
                self.assertNotEqual(generate(gpio), unused)

    def test_same_timestamp_cached_policy_cannot_claim_changed_source(self):
        with tempfile.TemporaryDirectory() as directory:
            mirror = self.generator_mirror(Path(directory))
            leaf = mirror / "tools/configure/policies/sdram.py"
            stamp = leaf.stat().st_mtime_ns
            original = leaf.read_bytes()
            revised = original.replace(b"SDRAM CAS", b"SDRAM cas")
            self.assertNotEqual(revised, original)
            py_compile.compile(str(leaf), doraise=True,
                               invalidation_mode=py_compile.PycInvalidationMode.TIMESTAMP)
            leaf.write_bytes(revised)
            os.utime(leaf, ns=(stamp, stamp))
            result = subprocess.run([
                sys.executable, "-I", "-B", "-c",
                "import sys; sys.path.insert(0, sys.argv[1]); "
                "from tools.configure.policies import sdram",
                str(mirror)], capture_output=True, text=True, timeout=30)
            self.assertNotEqual(result.returncode, 0)
            self.assertRegex(result.stderr, "Loaded policy.*sdram")

    def test_common_sdk_seals_every_static_assembly_mechanism_it_imports(self):
        names = set(dependencies.source_names("platform", None, sdk=True))
        required = {"tools/configure/generation/" + name + ".py" for name in (
            "__init__", "static_ir", "calls", "static_terms", "static_recipe", "static_endpoints",
            "static_fragments", "shared_irq", "platform_bindings", "header_projection")}
        required.update("tools/configure/" + name + ".py" for name in (
            "data_provider", "hardware_bindings", "domain_bridge",
            "domain_policies", "startup_memory"))
        self.assertFalse(required - names, "Unsealed configuration code: " +
                         ", ".join(sorted(required - names)))

    def test_common_sdk_bootstrap_does_not_import_any_family_descriptor(self):
        with patch.object(descriptor, "families", side_effect=AssertionError(
                "Unselected family metadata was loaded")):
            names = dependencies.source_names("platform", None, sdk=True)
        self.assertIn("tools/configure/data_provider.py", names)
        self.assertIn("tools/configure/hardware_assemblies.py", names)
        self.assertFalse(any(name.startswith("tools/configure/stm32f4/")
                             for name in names))

    def test_platform_and_runtime_seal_the_sdk_verifiers_without_ci(self):
        required = {"tools/nexus_tooling/__init__.py",
                    "tools/nexus_tooling/vendor_source.py",
                    "tools/nexus_tooling/vendor_import_identity.py"}
        for mode in ("platform", "runtime"):
            with self.subTest(mode=mode):
                paths, _ = dependencies.snapshot(mode=mode, sdk=True)
                self.assertFalse(required - paths.keys())
                self.assertFalse(any(path.startswith("scripts/ci/") for path in paths))

    def test_import_verifier_is_reloaded_and_failure_withdraws_the_bundle(self):
        source = configure.ROOT
        archive = source / "boards/gd32f403z_eval/assemblies/com0.toml"
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            output = root / "bundle"
            mirror = self.generator_mirror(root)
            with patch.object(dependencies, "ROOT", mirror):
                configure.configure(archive, output)
                script = mirror / "tools/nexus_tooling/vendor_source.py"
                script.write_text(script.read_text() + '\nraise ValueError("revised verifier")\n')
                with self.assertRaisesRegex(ValueError, "revised verifier"):
                    configure.configure(archive, output)
                self.assertFalse(output.exists())

    def test_import_verification_is_bound_only_for_the_selected_source(self):
        verifier = "tools/nexus_tooling/vendor_source.py"
        source = configure.ROOT
        archive = source / "boards/gd32f403z_eval/assemblies/com0.toml"
        git = source / "tools/configure/assemblies/qiming-baremetal-empty.toml"
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            output = root / "bundle"
            mirror = self.generator_mirror(root)

            def generate(assembly):
                configure.configure(assembly, output)
                paths = configure.load(output / "configuration_code_paths.json")
                identity = configure.load(output / "generator-identity.json")
                self.assertEqual(set(paths), {row["path"] for row in identity["files"]})
                dependencies.verify(paths, identity)
                return paths, identity["sha256"]

            with patch.object(dependencies, "ROOT", mirror):
                paths, previous = generate(archive)
                self.assertEqual(paths.get(verifier), str(mirror / verifier))
                selection = output / "selection.cmake"
                self.assertIn('set(NEXUS_INPUT_TREES "vendors/gigadevice/gd32f403/Firmware")',
                              selection.read_text())
                inputs = configure.load(output / "input_paths.json")
                lock = "vendors/gigadevice/gd32f403/source.lock.json"
                members = configure.load(source / lock)["files"]
                for entry in members:
                    member = Path(lock).parent / entry["path"]
                    self.assertEqual(inputs[member.as_posix()], str(source / member))
                unselected, before = generate(git)
                self.assertNotIn(verifier, unselected)
                self.assertIn('set(NEXUS_INPUT_TREES "")', selection.read_text())
                script = mirror / verifier
                script.write_bytes(script.read_bytes() + b"\n# verified edit\n")
                self.assertEqual(generate(git)[1], before)
                self.assertNotEqual(generate(archive)[1], previous)
                records = configure.load(output / "generator-identity.json")["files"]
                self.assertIn({"path": verifier,
                    "sha256": hashlib.sha256(script.read_bytes()).hexdigest()}, records)

    def test_data_selection_seals_common_engine_and_package_facts(self):
        path = configure.ROOT / "tools/configure/assemblies/qiming-baremetal-uart-dma.toml"
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "bundle"
            configure.configure(path, output)
            identity = configure.load(output / "generator-identity.json")
            resolved = configure.resolve_ir(path)
        names = {row["path"] for row in identity["files"]}
        self.assertIn("tools/configure/data_provider.py", names)
        self.assertIn("tools/configure/hardware_assemblies.py", names)
        self.assertFalse(any(name.startswith("tools/configure/stm32f4")
                             for name in names))
        inputs = {row["path"] for row in resolved.inputs}
        for relative in ("package.json", "facts/bindings.json", "facts/controllers.json",
                         "facts/clocks.json", "drivers/uart/binding.json"):
            self.assertTrue(any(name.endswith("soc/stm32/stm32f4/" + relative)
                                for name in inputs), relative)


if __name__ == "__main__":
    unittest.main()
