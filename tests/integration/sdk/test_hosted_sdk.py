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

    def test_hosted_export_and_installation_share_the_same_boundary(self):
        selection = sdk.resolve_selection(ROOT, backend="idf_freertos")
        files = sdk.required_files(ROOT, selection.profile)
        for name in ("cmake/SharedSources.cmake", "platform/hosted/src/hosted.c",
                     "components/algorithms/src/crc.c",
                     "components/algorithms/include/nexus/algorithms/crc.h",
                     "core/include/nexus/core/status.h",
                     "components/protocols/network/include/nexus/network/byte_stream.h",
                     "os/freertos/freertos.c", "os/freertos/task_runtime.c",
                     "os/freertos/include/nexus/os/detail/backend_storage.h",
                     "os/freertos/private/deadline.h", "dependencies/esp-idf.lock.json",
                     "dependencies/esp-idf-linux-cp312.txt"):
            with self.subTest(shared=name):
                self.assertIn(name, files)
        for name in ("arch/arm/cortex_m/nx_arch_cortex_m.c", "arch/native/nx_arch_native.c",
                     "boards/stm32f103rb_nucleo/board.json", "drivers/ip/bxcan/can_controller.c",
                     "components/algorithms/src/pid.c", "cmake/package/verify_consumers.py",
                     "cmake/package/verification/at24c02/main.cpp",
                     "tools/configure/assemblies/qiming-baremetal-gpio.toml",
                     "os/baremetal/notify.c", "os/freertos/include/FreeRTOSConfig.h",
                     "os/threadx/threadx.c", "os/native/native.c", "os/freertos/mpu/task.c",
                     "platform/clock_domain/src/clock_domain.c", "dependencies/threadx.lock.json"):
            with self.subTest(unselected=name):
                self.assertFalse(name in files)
                with self.assertRaisesRegex(sdk.SDKError, "Unselected source payload"):
                    sdk.check_selected_source_scope(selection, (name,), (name,))

    def test_mixed_ownership_rejected(self):
        for option in (dict(packages=["stm32f4"]), dict(components=["network"]),
                       dict(host_support=True)):
            with self.assertRaises(sdk.SDKError):
                sdk.source_profile(backend="idf_freertos", **option)
