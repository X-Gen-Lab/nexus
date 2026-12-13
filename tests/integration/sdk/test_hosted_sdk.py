"""A hosted SDK uses the product's kernel and network stack exclusively."""
import unittest

from cmake.package import package_source_sdk as sdk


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
