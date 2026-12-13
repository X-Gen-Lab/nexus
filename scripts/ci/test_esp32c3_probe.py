"""Exercise the IDF probe's rejection logic without requiring the SDK."""
from pathlib import Path
import unittest

import esp32c3_probe as probe


class VendorOwnershipTests(unittest.TestCase):
    def test_scheduler_must_come_from_the_one_idf_kernel(self):
        symbols = [
            "app.elf:4200cdac T vTaskStartScheduler",
            "esp-idf/freertos/libfreertos.a:tasks.c.obj:00000000 T vTaskStartScheduler",
        ]
        expected = {"vTaskStartScheduler": "freertos"}
        probe.check_symbols(symbols, "app.elf", expected)
        other = "esp-idf/main/libmain.a:other.obj:00000000 T vTaskStartScheduler"
        for invalid in (symbols[1:], symbols[:1], [symbols[0], other],
                        [*symbols, other], [*symbols, symbols[0]]):
            with self.subTest(invalid=invalid), self.assertRaisesRegex(ValueError, "vTaskStartScheduler"):
                probe.check_symbols(invalid, "app.elf", expected)

    def test_idf_tick_is_observed_and_never_replaced(self):
        config = {"IDF_TARGET": "esp32c3", "IDF_TARGET_ARCH": "riscv",
                  "FREERTOS_HZ": 100, "FREERTOS_UNICORE": True}
        self.assertEqual(probe.kernel_tick(config, None), 100)
        self.assertEqual(probe.kernel_tick(config, 100), 100)
        with self.assertRaisesRegex(ValueError, "tick"):
            probe.kernel_tick(config, 101)
        self.assertEqual(config["FREERTOS_HZ"], 100)
        for key, value in (("IDF_TARGET", "esp32"), ("IDF_TARGET_ARCH", "xtensa"),
                           ("FREERTOS_HZ", True), ("FREERTOS_HZ", 0),
                           ("FREERTOS_UNICORE", False)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                probe.kernel_tick({**config, key: value}, None)

    def test_only_idf_owns_startup_and_freertos(self):
        sdk, build = Path("idf"), Path("build")
        kernel = sdk / "components/freertos/FreeRTOS-Kernel/tasks.c"
        startup = sdk / "components/esp_system/port/cpu_start.c"
        sources = [kernel, startup, probe.CRC, probe.MAIN]
        probe.check_sources(sources, sdk, build, False)
        for bad in (sources[1:], sources[:-1], [*sources, kernel], [*sources, Path("ext/freertos/tasks.c")],
                    [*sources, build / "another_startup.S"], [*sources, probe.ROOT / "core/src/time.c"]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                probe.check_sources(bad, sdk, build, False)
        with self.assertRaises(ValueError):
            probe.check_sources(sources, sdk, build, True)

    def test_rv32_object_and_final_image_are_not_interchangeable(self):
        header = bytearray(52)
        header[:7] = b"\x7fELF\x01\x01\x01"
        header[16], header[18], header[36] = 2, 243, 1
        probe.check_elf(header, executable=True)
        with self.assertRaises(ValueError):
            probe.check_elf(header, executable=False)
        for pos, value in ((4, 2), (5, 2), (18, 40), (36, 5)):
            invalid = bytearray(header)
            invalid[pos] = value
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                probe.check_elf(invalid, executable=True)
