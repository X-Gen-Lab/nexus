"""Link the public motion I/O consumer outside the checkout on STM32F407."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from tools.measurement.elf import Elf32


class ChassisTests(unittest.TestCase):
    def test_static_owner_and_feedback_paths_survive_link(self):
        fixture = Path(__file__).resolve().parent / "chassis"
        cmake = fixture.parents[3] / "cmake"
        with tempfile.TemporaryDirectory(prefix="chassis ") as directory:
            source = shutil.copytree(fixture, Path(directory) / "application")
            build = Path(directory) / "build"
            for command in (
                ["cmake", "-S", source, "-B", build, "-G", "Ninja",
                 f"-DNexus_DIR={cmake}", "-DCMAKE_BUILD_TYPE=Release",
                 f"-DCMAKE_TOOLCHAIN_FILE={cmake / 'toolchains/arm-gcc.cmake'}"],
                ["cmake", "--build", build, "--target", "chassis", "--parallel", "2"],
            ):
                result = subprocess.run(command, capture_output=True, text=True, timeout=180)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            image = Elf32((build / "bin/chassis.elf").read_bytes())
            strong = {s["name"] for s in image.defined_symbols if s["binding"] == 1}
            required = {"nx_permanent_task_start", "xTaskCreateStatic",
                        "vTaskStartScheduler", "vTaskSuspend",
                        "nx_platform_stop", "nx_encoder_stop", "nx_pwm_port_stop",
                        "nx_encoder_read", "nx_pwm_port_set", "nx_adc_port_sample",
                        "nx_uart_port_submit", "nx_request_result", "USART1_IRQHandler"}
            self.assertFalse(required - strong, required - strong)
            self.assertFalse(strong & {"nx_task_start", "nx_task_join_until",
                                       "xTaskCreate", "pvPortMalloc", "vPortFree"})
            self.assertEqual(image.symbol("__nx_heap_start"), image.symbol("__nx_heap_end"))
