"""Exact SoC packages preserve loading, common types and test discovery."""
import dataclasses
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from tools.configure import configure
from tools.configure.data_provider import DataProvider
from tools.configure.providers import common, descriptor, maintained


ROOT = Path(__file__).resolve().parents[5]
PACKAGES = {
    "native": ("native", "tests/support/native"),
    "stm32f4": ("stm32", "soc/stm32/stm32f4"),
}
CONFIGURATIONS = {
    "native": "tests/support/native/configure",
    "stm32f4": "",
}


class FamilyLoadingTests(unittest.TestCase):
    def test_native_metadata_does_not_import_the_provider_loader(self):
        code = ("import sys; import tests.support.native.descriptor; "
                "assert 'tools.configure.providers.descriptor' not in sys.modules")
        result = subprocess.run([sys.executable, "-B", "-c", code],
                                cwd=ROOT, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_native_descriptor_checks_the_explicit_factory_result(self):
        family = descriptor.maintained("native", test_support=True)
        fixture = SimpleNamespace(describe=lambda factory: factory(**dataclasses.asdict(family)))
        with patch.object(descriptor, "import_module", return_value=fixture):
            self.assertEqual(descriptor.maintained("native", test_support=True), family)
            for invalid in (None, object(), dataclasses.replace(family, family="other")):
                fixture.describe = lambda factory, value=invalid: value
                with self.subTest(invalid=invalid), self.assertRaisesRegex(
                        common.ConfigurationError, "Invalid Native fixture metadata"):
                    descriptor.maintained("native", test_support=True)
            del fixture.describe
            with self.assertRaisesRegex(common.ConfigurationError, "Invalid Native fixture metadata"):
                descriptor.maintained("native", test_support=True)

    def test_f4_generation_seals_the_loaded_configuration_modules(self):
        code = "\n".join((
            "import json, pathlib, sys, tempfile",
            "from tools.configure import configure",
            "root = pathlib.Path(sys.argv[1])",
            "with tempfile.TemporaryDirectory() as temporary:",
            "    output = pathlib.Path(temporary) / 'generated'",
            "    configure.configure(root / sys.argv[2], output)",
            "    identity = json.loads((output / 'generator-identity.json').read_text())",
            "names = {item['path'] for item in identity['files']}",
            "loaded = {pathlib.Path(module.__file__).relative_to(root).as_posix()",
            "          for name, module in tuple(sys.modules.items())",
            "          if name.startswith('tools.configure')",
            "          and getattr(module, '__file__', None)}",
            "assert loaded <= names, sorted(loaded - names)",
        ))
        result = subprocess.run([
            sys.executable, "-B", "-c", code, str(ROOT),
            "tests/integration/assemblies/f407_power_stage/control.toml"],
            capture_output=True, text=True, check=False, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_descriptors_declare_exact_paths_without_family_name_inference(self):
        fields = {field.name for field in dataclasses.fields(
            descriptor.FamilyDescriptor)}
        self.assertLessEqual({"vendor", "source_directory",
                              "configuration_directory"}, fields)
        for family, (vendor, directory) in PACKAGES.items():
            with self.subTest(family=family):
                item = descriptor.maintained(family, test_support=(family == "native"))
                self.assertEqual(item.vendor, vendor)
                self.assertEqual(item.source_directory, directory)
                self.assertEqual(item.configuration_directory,
                                 CONFIGURATIONS[family])

    def test_production_uses_data_and_native_requires_explicit_test_support(self):
        provider = maintained("stm32f4")
        self.assertIs(type(provider), DataProvider)
        self.assertEqual(provider.package.manifest_path,
                         ROOT / "soc/stm32/stm32f4/package.json")
        native = maintained("native", test_support=True)
        self.assertEqual(native.__name__, "tests.support.native.configure")
        self.assertEqual(Path(native.__file__).resolve(),
                         ROOT / "tests/support/native/configure/__init__.py")
        with self.assertRaises(common.ConfigurationError):
            maintained("native")

    def test_selected_native_package_does_not_import_mcu_adapters(self):
        code = (
            "import sys; sys.path.insert(0, sys.argv[1]); "
            "from tools.configure.providers import maintained; "
            "provider = maintained('native', test_support=True); "
            "assert provider.__name__ == 'tests.support.native.configure'; "
            "assert not any(name.startswith('tools.configure.stm32f4') "
            "for name in sys.modules)"
        )
        result = subprocess.run([sys.executable, "-I", "-c", code, str(ROOT)],
                                capture_output=True, text=True, check=False)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_native_construction_and_rejection_share_canonical_types(self):
        result = configure.resolve_ir(
            ROOT / "tests/support/native/assemblies/native-gpio.toml", test_support=True)
        provider = maintained("native", test_support=True)
        construction = provider.constructor(
            result.controllers[0], result, result.board_bindings,
            result.routes, result.devices)
        self.assertIs(type(construction), common.Construction)
        with self.assertRaises(common.ConfigurationError):
            maintained("../native", test_support=False)

    def test_absolute_cli_ignores_ambient_configuration_packages(self):
        with tempfile.TemporaryDirectory(prefix="configuration package ") as name:
            directory = Path(name)
            for package in ("tools", "soc", "providers"):
                (directory / (package + ".py")).write_text(
                    "raise RuntimeError('ambient package executed')\n")
            output = directory / "generated"
            environment = {**os.environ, "PYTHONPATH": str(directory)}
            result = subprocess.run([
                sys.executable, "-B", str(ROOT / "tools/configure/configure.py"),
                "--assembly", str(ROOT /
                                  "tests/support/native/assemblies/native-gpio.toml"),
                "--output", str(output), "--test-support"], cwd=directory, env=environment,
                capture_output=True, text=True, check=False)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            identity = json.loads((output / "generator-identity.json").read_text())
            names = {item["path"] for item in identity["files"]}
            self.assertIn("tests/support/native/configure/bindings.py", names)
            self.assertNotIn("tools/configure/providers/native/bindings.py", names)

    def test_family_tests_remain_in_the_ordinary_configure_discovery(self):
        suite = unittest.TestLoader().discover(
            str(ROOT / "tools/configure"), pattern="test_stm32f4_family.py",
            top_level_dir=str(ROOT))

        def cases(items):
            for item in items:
                if isinstance(item, unittest.TestSuite):
                    yield from cases(item)
                else:
                    yield item.id()

        identities = set(cases(suite))
        self.assertFalse(any("_FailedTest" in item for item in identities))
        self.assertTrue(any(item.startswith("tools.configure.tests.resources.peripherals.test_stm32f4_family.")
                            for item in identities))


if __name__ == "__main__":
    unittest.main()
