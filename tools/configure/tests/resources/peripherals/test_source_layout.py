"""Manufacturer source layout preserves exact family and SDK boundaries."""
from tools.configure.tests.native_fixture import native_fixture
from pathlib import Path
import importlib.util
import json
import tempfile
import unittest

from tools.configure import configure
from tools.configure.providers import descriptor


ROOT = Path(__file__).resolve().parents[5]


class SourceLayoutTests(unittest.TestCase):
    def test_exact_family_descriptors_resolve_manufacturer_fact_paths(self):
        sources = {}
        for path in (ROOT / "soc").glob("*/*/package.json"):
            manifest = json.loads(path.read_text())
            if manifest.get("scope", "production") == "production":
                sources[manifest["family"]] = (path, manifest)
        self.assertEqual({item.family for item in descriptor.families()}, set(sources))
        for family, (path, manifest) in sources.items():
            with self.subTest(family=family):
                item = descriptor.maintained(family)
                directory = path.parent.relative_to(ROOT)
                self.assertEqual(item.source_directory, directory.as_posix())
                expected = {(directory / name).as_posix() for name in manifest["facts"].values()}
                self.assertTrue((expected | {path.relative_to(ROOT).as_posix()}).issubset(item.fact_files))
                if family in {"stm32f1", "stm32f4"}:
                    self.assertTrue({"controllers", "clocks"}.issubset(manifest["facts"]))
                self.assertEqual(item.configuration_modules, ())
                self.assertTrue(all((ROOT / name).is_file() for name in item.fact_files))
                self.assertFalse((ROOT / "soc" / family).exists())

    def test_platform_generation_exports_selected_source_directory(self):
        assembly = ROOT / (
            "tools/configure/assemblies/qiming-baremetal-uart.toml")
        with tempfile.TemporaryDirectory() as temporary:
            output = Path(temporary) / "generated"
            configure.configure(assembly, output, test_support=native_fixture(assembly))
            selection = (output / "selection.cmake").read_text()
            self.assertIn('set(NEXUS_SOC_FAMILY "stm32f4")', selection)
            self.assertIn(
                'set(NEXUS_SOC_SOURCE_DIRECTORY "soc/stm32/stm32f4")',
                selection)

    def test_sdk_payload_and_arch_sources_use_arm_namespace(self):
        path = ROOT / "cmake/package/package_source_sdk.py"
        spec = importlib.util.spec_from_file_location("layout_sdk", path)
        package = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(package)
        required = set(package.default_source_files())
        self.assertIn("arch/arm/cortex_m/nx_arch_cortex_m.c", required)
        self.assertIn("arch/arm/cortex_m/nx_arch_cycle.c", required)
        self.assertNotIn("arch/cortex_m/nx_arch_cortex_m.c", required)
        self.assertTrue((ROOT /
                         "arch/arm/cortex_m/private/compiler.h").is_file())
        self.assertFalse((ROOT / "arch/cortex_m").exists())

    def test_usb_host_hs_and_optional_middleware_have_complete_sdk_sources(self):
        path = ROOT / "cmake/package/package_source_sdk.py"
        spec = importlib.util.spec_from_file_location("usb_layout_sdk", path)
        package = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(package)
        required = set(package.default_source_files())
        expected = {
            "soc/stm32/stm32f4/drivers/usb/usb_hs_clock.c",
            "soc/stm32/stm32f4/drivers/usb/usb_hal_time.c",
            "soc/stm32/stm32f4/drivers/usb/stm32f407_usb_hs_clock.h",
            "soc/stm32/stm32f4/drivers/usb/stm32f407_usb_hs_cold.h",
            "soc/stm32/stm32f4/drivers/usb/stm32f407_usb_pins.h",
            "soc/stm32/stm32f4/drivers/usb/stm32f407_usb_phy.h",
            "soc/stm32/stm32f4/sdk/hal_config/usb/stm32f4xx_hal_conf.h",
            "components/protocols/st_usb/CMakeLists.txt",
            "components/protocols/st_usb/private/usbh_conf.h",
            "components/protocols/st_usb/private/usb_host_stack.h",
            "components/protocols/st_usb/src/usb_host_stack.c",
            "components/protocols/st_usb_device/CMakeLists.txt",
            "components/protocols/st_usb_device/private/usbd_conf.h",
            "components/protocols/st_usb_device/private/usb_device_stack.h",
            "components/protocols/st_usb_device/src/usb_device_stack.c",
            "tools/maintenance/st_usb_lock.py",
        }
        self.assertFalse(expected - required, expected - required)
        self.assertTrue(all((ROOT / path).is_file() for path in required))



if __name__ == "__main__":
    unittest.main()
