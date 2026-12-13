"""A hosted SDK uses the product's kernel and network stack exclusively."""
import importlib.util
from pathlib import Path
import unittest

# A pip-installed CMake owns the "cmake" import name on development hosts.
ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location(
    "hosted_source_sdk", ROOT / "cmake/package/package_source_sdk.py")
sdk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sdk)


class HostedSDKTests(unittest.TestCase):
    def test_isolated_sources(self):
        profile = sdk.source_profile(backend="idf_freertos")
        self.assertEqual([], profile["packages"])
        self.assertEqual({}, sdk.runtime_dependency_closure(profile))
        for path in ("soc/espressif/uart.c", "tools/esp_idf/generate.py",
                     "integrations/esp_idf/nexus/CMakeLists.txt",
                     "boards/espressif/esp32c3/board.json"):
            self.assertTrue(sdk.selected(path, profile=profile))
            self.assertFalse(sdk.selected(path))
        self.assertFalse(sdk.selected("soc/stm32/stm32f4/package.json", profile=profile))

    def test_mixed_ownership_rejected(self):
        for option in (dict(packages=["stm32f4"]), dict(components=["network"]),
                       dict(host_support=True)):
            with self.assertRaises(sdk.SDKError):
                sdk.source_profile(backend="idf_freertos", **option)
