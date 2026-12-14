"""Hosted binding admission, static output and failed reconfiguration."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
BOARDS = HERE.parents[1] / "boards/espressif"
SOC = HERE.parents[1] / "soc/espressif/facts"


def sdk(target):
    facts = json.loads((SOC / (target + ".json")).read_text())
    cores = facts["caps"]["SOC_CPU_CORES_NUM"]
    switches = {"IDF_TARGET_" + target.upper(): True}
    minimum, maximum = {
        "esp32c3": (3, 199), "esp32": (0, 399), "esp32s3": (0, 99), "esp32c6": (0, 99)
    }[target]
    for prefix in ("ESP", target.upper()):
        switches[prefix + "_REV_MIN_FULL"] = minimum
        switches[prefix + "_REV_MAX_FULL"] = maximum
    switches.update(PM_ENABLE=False, SOC_I2S_SUPPORTED=True)
    if target != "esp32":
        switches["SOC_USB_SERIAL_JTAG_SUPPORTED"] = True
    if target == "esp32s3":
        switches.update(SOC_USB_OTG_SUPPORTED=True, SOC_LCDCAM_CAM_SUPPORTED=True,
                        SOC_LCD_RGB_SUPPORTED=True)
    if target in ("esp32", "esp32s3"):
        switches.update(SOC_SDMMC_HOST_SUPPORTED=True, SOC_LCD_I80_SUPPORTED=True)
        switches["SPIRAM"] = False
    return dict(facts["caps"], **switches, FREERTOS_SMP=False,
                ESP_CONSOLE_UART_CUSTOM=False, ESP_CONSOLE_UART=True,
                RTC_CLK_SRC_EXT_CRYS=False, RTC_CLK_SRC_EXT_OSC=False,
                IDF_TARGET=target, IDF_TARGET_ARCH=facts["arch"],
                FREERTOS_NUMBER_OF_CORES=cores, FREERTOS_HZ=100,
                FREERTOS_UNICORE=cores == 1, ESP_TASK_WDT_EN=True,
                ESP_TASK_WDT_INIT=True, ESP_CONSOLE_UART_NUM=0,
                ESPTOOLPY_FLASHSIZE="2MB", XTAL_FREQ=40,
                ESP_DEFAULT_CPU_FREQ_MHZ=160)


class HostedTests(unittest.TestCase):
    def setUp(self):
        storage = tempfile.TemporaryDirectory()
        self.addCleanup(storage.cleanup)
        self.root = Path(storage.name)
        self.output = self.root / "generated"
        self.config = self.root / "assembly.toml"
        self.sdkconfig = self.root / "sdkconfig.json"
        self.changes = {}
        self.example = (BOARDS / "esp32c3/example.toml").read_text()

    def invoke(self, target, text, *extra):
        self.config.write_text(text)
        config = sdk(target if target.startswith("esp") else "esp32c3")
        self.sdkconfig.write_text(json.dumps({**config, **self.changes}))
        return subprocess.run(
            [sys.executable, str(HERE / "generate.py"), "--target", target,
             "--sdkconfig", str(self.sdkconfig), "--config", str(self.config),
             "--output", str(self.output), *extra],
            cwd=self.root, capture_output=True, text=True,
        )

    def run_cli(self, target, text, refusal=None):
        proc = self.invoke(target, text)
        if refusal:
            self.assertEqual(proc.returncode, 2, proc.stderr)
            self.assertIn(refusal, proc.stderr)
            self.assertFalse(self.output.exists())
            return None
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return {p.name: p.read_text() for p in self.output.iterdir()}

    def test_s3_requires_quad_flash(self):
        self.changes = {"ESPTOOLPY_OCT_FLASH": True, "ESPTOOLPY_FLASHMODE_OPI": True}
        self.run_cli("esp32s3", (BOARDS / "esp32s3/example.toml").read_text(), "quad flash")

    def test_static_bindings(self):
        for target, gpio, tx, rx in (
            ("esp32c3", 3, 0, 1), ("esp32s3", 4, 5, 6),
            ("esp32", 21, 22, 23), ("esp32c6", 21, 22, 23),
        ):
            with self.subTest(target=target):
                config = (BOARDS / target / "example.toml").read_text()
                result = self.run_cli(target, config)
                self.assertEqual(result, self.run_cli(target, config))
                source = result["nx_idf_bindings.c"]
                self.assertIn(f"nx_esp_gpio_init(&gpio, {gpio}u, true, false)", source)
                self.assertIn(f"nx_esp_uart_init(&uart, 1u, {tx}u, {rx}u, 115200u)", source)
                self.assertIn("nx_idf_detach", result["nx_idf_bindings.h"])
                audit = json.loads(result["resolved.json"])
                self.assertEqual(audit["target"], target)
                owners = {item["owner"] for item in audit["resources"]["claims"]}
                self.assertLessEqual({"pwm", "exti", "timer", "watchdog"}, owners)
                self.assertEqual("i2c" in owners, target != "esp32")
                self.assertEqual("spi" in owners, target != "esp32c3")
                self.assertIn("nx_hosted_attach", source)
                self.assertEqual("nx_esp_i2c_init" in source, target != "esp32")
                self.assertEqual(audit["runtime"]["tick_hz"], 100)
                self.assertEqual(audit["hil"], "not_executed")

    def test_classic_esp32_rejects_implicit_gpio_recovery(self):
        config = (BOARDS / "esp32/example.toml").read_text()
        config += '\n[i2c]\nmode = "master"\nport = 0\nsda = 25\nscl = 26\naddress = 80\n'
        self.run_cli("esp32", config, "GPIO recovery")

    def test_refusals(self):
        for old, new, error in (
            ("V1", "V2", "pcb"),
            ("channel = 0", "channel = 1", "pwm.channel"),
            ("timer = 0", "timer = 2", "pwm.timer"),
            ("sda = 4", "sda = 3", "i2c.sda"),
            ("scl = 5", "scl = 4", "i2c.scl"),
            ("address = 80", "address = 127", "i2c.address"),
            ("idf_dynamic", "static", "timer.allocation"),
            ("tick_hz = 100", "tick_hz = 1000", "tick_hz"),
            ("pin = 3", "pin = 2", "gpio.pin"),
            ("pin = 3", "pin = 12", "gpio.pin"),
            ("pin = 3", "pin = 18", "gpio.pin"),
            ("pin = 3", "pin = 20", "gpio.pin"),
            ("schema = 2", "schema = 2.0", "schema"),
            ("idf_freertos", "threadx", "backend"),
            ("output", "input", "gpio.mode"),
            ("fifo", "dma", "uart.mode"),
            ("port = 1", "port = 0", "uart.port"),
            ("pin = 3", "pin = true", "gpio.pin"),
            ("pin = 3", "pin = 8", "gpio.pin"),
            ("tx = 0", "tx = 1", "uart.rx"),
            ("tx = 0", "tx = 3", "gpio.pin"),
            ("115200", "115201", "uart.baud"),
            ("115200", "9599", "uart.baud"),
            ("115200", "115200\nowner = 'other'", "uart"),
        ):
            with self.subTest(new=new):
                self.assertIn(old, self.example)
                self.run_cli("esp32c3", self.example.replace(old, new), error)

    def test_malformed_facts(self):
        from tools.esp_idf.generate import plan

        facts = json.loads((BOARDS / "esp32c3/board.json").read_text())
        board_path = self.root / "board.json"
        self.config.write_text(self.example)
        self.sdkconfig.write_text(json.dumps(sdk("esp32c3")))
        for bad_pins in ([3, False, 1], [3, 0, 1, 1], [3, 0, 1, 99], None):
            with self.subTest(pins=bad_pins):
                board_path.write_text(json.dumps(dict(facts, header_pins=bad_pins)))
                with self.assertRaisesRegex(ValueError, "header_pins"):
                    plan("esp32c3", self.config, board_path, self.sdkconfig)

    def test_linked_input_withdraws_old_bindings(self):
        original = self.config
        alias = self.root / "linked.toml"
        alias.symlink_to(original)
        directory = self.root / "linked-parent"
        directory.symlink_to(self.root, target_is_directory=True)
        for path in (alias, directory / original.name):
            with self.subTest(path=path):
                self.config = original
                self.run_cli("esp32c3", self.example)
                self.config = path
                self.run_cli("esp32c3", self.example, "symlink")

    def test_stale_bundle_withdrawn(self):
        self.run_cli("esp32c3", self.example)
        self.run_cli("esp32", self.example, "target")
        self.run_cli("esp32c3", self.example)
        self.run_cli("../esp32c3", self.example, "target")
        self.run_cli("esp32c3", self.example)
        self.run_cli("esp32c3", self.example + "[uart]", "uart")

    def test_provider_change_requires_new_build_graph(self):
        initial = self.run_cli("esp32c3", self.example)
        bindings = json.loads(initial["resolved.json"])["bindings"]
        args = ["--expect-providers", *(item["kind"] for item in bindings)]
        proc = self.invoke("esp32c3", self.example.replace("115200", "9600"), *args)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        alternate = (BOARDS / "esp32c3/spi.toml").read_text()
        proc = self.invoke("esp32c3", alternate, *args)
        self.assertEqual(proc.returncode, 2, proc.stderr)
        self.assertIn("provider selection changed", proc.stderr)
        self.assertFalse(self.output.exists())
        self.run_cli("esp32c3", alternate)

    def test_sdk_disagreements(self):
        for key, value in (
            ("IDF_TARGET", "esp32"), ("IDF_TARGET_ARCH", "xtensa"),
            ("SOC_CPU_CORES_NUM", 2), ("FREERTOS_HZ", True),
            ("FREERTOS_UNICORE", False), ("FREERTOS_NUMBER_OF_CORES", 2),
            ("ESPTOOLPY_FLASHSIZE", "8MB"), ("SPIRAM", True),
            ("ESP_CONSOLE_UART_NUM", 1), ("ESP_TASK_WDT_INIT", False),
            ("RTC_CLK_SRC_EXT_CRYS", True), ("XTAL_FREQ", 26),
            ("ESP_CONSOLE_UART_TX_GPIO", 5), ("SOC_UART_HP_NUM", 0),
        ):
            with self.subTest(key=key):
                self.changes = {key: value}
                self.run_cli("esp32c3", self.example, key)

    def test_missing_sdk_settings(self):
        from tools.esp_idf.generate import plan

        board = BOARDS / "esp32s3/board.json"
        for key in ("ESP_CONSOLE_UART_NUM", "ESP_CONSOLE_UART_CUSTOM", "SPIRAM",
                    "FREERTOS_SMP", "IDF_TARGET_ESP32S3", "ESP_CONSOLE_UART_TX_GPIO"):
            with self.subTest(key=key):
                values = sdk("esp32s3")
                if key == "ESP_CONSOLE_UART_TX_GPIO":
                    values["ESP_CONSOLE_UART_CUSTOM"] = True
                else:
                    del values[key]
                self.sdkconfig.write_text(json.dumps(values))
                with self.assertRaisesRegex(ValueError, key):
                    plan("esp32s3", board.with_name("example.toml"), board, self.sdkconfig)

    def test_revision_window_and_clock(self):
        from tools.esp_idf.generate import plan

        self.config.write_text(self.example)
        for changes, reason in (
            ({"ESP32C3_REV_MIN_FULL": 4}, "ESP32C3_REV_MIN_FULL"),
            ({"ESP32C3_REV_MAX_FULL": 99}, "ESP32C3_REV_MAX_FULL"),
            ({"ESP_REV_MIN_FULL": False}, "ESP_REV_MIN_FULL"),
            ({"ESP_REV_MIN_FULL": 7, "ESP32C3_REV_MIN_FULL": 7}, "ESP_REV_MIN_FULL"),
            ({"ESP_REV_MAX_FULL": 100, "ESP32C3_REV_MAX_FULL": 100}, "ESP_REV_MAX_FULL"),
            ({"PM_ENABLE": True}, "PM_ENABLE"),
            ({"SOC_USB_OTG_SUPPORTED": True}, "SOC_USB_OTG_SUPPORTED"),
            ({"SOC_I2S_SUPPORTED": False}, "SOC_I2S_SUPPORTED"),
        ):
            with self.subTest(changes=changes):
                self.sdkconfig.write_text(json.dumps({**sdk("esp32c3"), **changes}))
                with self.assertRaisesRegex(ValueError, reason):
                    plan("esp32c3", self.config, BOARDS / "esp32c3/board.json", self.sdkconfig)

    def test_resolved_revisions(self):
        for target, minimum, supported in (
            ("esp32", 0, [300, 301]), ("esp32", 301, [301]),
            ("esp32c3", 3, [101]), ("esp32s3", 1, [1, 2]), ("esp32c6", 2, [2]),
        ):
            with self.subTest(target=target, minimum=minimum):
                self.changes = {"ESP_REV_MIN_FULL": minimum,
                                target.upper() + "_REV_MIN_FULL": minimum}
                result = self.run_cli(target, (BOARDS / target / "example.toml").read_text())
                runtime = json.loads(result["resolved.json"])["runtime"]
                self.assertEqual(runtime["rev_min_full"], minimum)
                self.assertEqual(runtime["eligible_revisions"], supported)
                self.assertIs(runtime["pm_enable"], False)
                self.assertIn("SOC_I2S_SUPPORTED", runtime["soc_capabilities"])

    def test_unbound_peripherals_rejected(self):
        for name in ("usb", "i2s", "camera", "sdmmc", "lcd"):
            with self.subTest(name=name):
                config = (BOARDS / "esp32s3/example.toml").read_text()
                self.run_cli("esp32s3", config + f"\n[{name}]\n", name)

    def test_variants(self):
        alternate = (BOARDS / "esp32c3/spi.toml").read_text()
        result = self.run_cli("esp32c3", alternate)
        self.assertIn("nx_esp_spi_init", result["nx_idf_bindings.c"])
        self.run_cli("esp32c3", alternate.replace("cs = 4", "cs = 6"), "spi.cs")
        psram = (BOARDS / "esp32s3/psram.toml").read_text()
        self.run_cli("esp32s3", psram, "SPIRAM")
        self.changes = dict(SPIRAM=True, SPIRAM_MODE_OCT=True, SPIRAM_BOOT_INIT=True)
        self.run_cli("esp32s3", psram)
        self.changes["SPIRAM_MODE_OCT"] = False
        self.run_cli("esp32s3", psram, "SPIRAM_MODE_OCT")

    def test_unowned_output_preserved(self):
        self.output.mkdir()
        original = self.output / "foreign"
        original.write_text("user")
        proc = self.invoke("esp32c3", self.example)
        self.assertEqual(proc.returncode, 2)
        self.assertIn("owned configuration", proc.stderr)
        self.assertEqual(original.read_text(), "user")


if __name__ == "__main__":
    unittest.main()
