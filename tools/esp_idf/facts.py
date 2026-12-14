"""Intersect reviewed hardware, IDF Kconfig results and authored requirements."""

from dataclasses import dataclass
import json
import re

from tools.configure.providers.common import fail
from tools.configure.resource_graph import number
from tools.configure.validation import obj, text, unique


@dataclass(frozen=True)
class Runtime:
    arch: str
    cores: int
    tick_hz: int
    psram: bool
    cpu_mhz: int
    flash_mb: int
    rev_min_full: int
    rev_max_full: int
    eligible_revisions: tuple[int, ...]
    pm_enable: bool
    soc_capabilities: tuple[str, ...]


@dataclass(frozen=True)
class Board:
    chip: str
    module: str
    pcb: str
    flash_mb: int
    psram_mb: int
    xtal_mhz: int
    io_mv: int
    pins: tuple[int, ...]


def read_json(raw):
    def mapping(pairs):
        unique([key for key, _ in pairs], "JSON fields")
        return dict(pairs)

    value = json.loads(raw, object_pairs_hook=mapping)
    if not isinstance(value, dict):
        fail("Expected a JSON object")
    return value


def expect(data, key, expected):
    if type(data.get(key)) is not type(expected) or data[key] != expected:
        fail(f"{key} expected {expected!r}, got {data.get(key)!r}")


def pin_list(data, key, count):
    pins = data[key]
    if not isinstance(pins, list):
        fail(f"{key} must be a pin list")
    for pin in pins:
        number(pin, 0, count - 1, key)
    unique(pins, key)
    return tuple(pins)


def revision_window(target, facts, sdk):
    """IDF uses major * 100 + minor. The image interval can span several modules."""
    obj(facts, {"min_choices", "max_full", "reviewed"}, context="revision")
    maximum = number(facts["max_full"], 0, 999, "revision.max_full")
    for key in ("min_choices", "reviewed"):
        if not isinstance(facts[key], list) or not facts[key]:
            fail(f"Missing revision.{key}")
        for value in facts[key]:
            number(value, 0, maximum, "revision." + key)
        unique(facts[key], "revision." + key)
    minimum = number(sdk.get("ESP_REV_MIN_FULL"), 0, maximum, "ESP_REV_MIN_FULL")
    if minimum not in facts["min_choices"]:
        fail("ESP_REV_MIN_FULL is not an IDF Kconfig choice")
    expect(sdk, "ESP_REV_MAX_FULL", maximum)
    expect(sdk, target.upper() + "_REV_MIN_FULL", minimum)
    expect(sdk, target.upper() + "_REV_MAX_FULL", maximum)
    admitted = tuple(rev for rev in facts["reviewed"] if minimum <= rev <= maximum)
    if not admitted:
        fail("ESP_REV_MIN_FULL excludes all reviewed module revisions")
    return minimum, maximum, admitted


def silicon_interfaces(facts, sdk):
    """Record silicon support separately from the available Nexus bindings."""
    obj(facts, {"SOC_USB_SERIAL_JTAG_SUPPORTED", "SOC_USB_OTG_SUPPORTED",
                "SOC_I2S_SUPPORTED", "SOC_SDMMC_HOST_SUPPORTED", "SOC_LCD_I80_SUPPORTED",
                "SOC_LCD_RGB_SUPPORTED", "SOC_LCDCAM_CAM_SUPPORTED"}, context="interfaces")
    for key, available in facts.items():
        if type(available) is not bool:
            fail(f"Invalid capability {key}")
        # IDF omits undefined SOC_* symbols from sdkconfig.json.
        if available or key in sdk:
            expect(sdk, key, available)
    return tuple(sorted(key for key, value in facts.items() if value))


def check_facts(target, soc, board):
    obj(soc, {"target", "arch", "chips", "max_cpu_mhz", "strap", "usb",
              "flash_psram", "rtc", "caps", "source", "revision", "interfaces"}, context="SoC")
    obj(board, {"target", "pcb", "profiles", "xtal_mhz", "io_mv", "header_pins",
                "console", "rgb_led", "source", "schematic", "datasheet"}, context="board")
    for source in (board, soc):
        expect(source, "target", target)
        text(source["source"], "source")
    for key in ("schematic", "datasheet", "pcb"):
        text(board[key], key)


def reconcile(target, data, soc, board, sdk):
    check_facts(target, soc, board)
    expect(data, "target", target)
    expect(data, "pcb", board["pcb"])
    name = text(data["board"], "board")
    if not isinstance(board["profiles"], dict) or name not in board["profiles"]:
        fail(f"Unknown board {name} for {target}")
    part = board["profiles"][name]
    obj(part, {"chip", "module", "flash_mb", "psram_mb"}, context="module")
    text(part["module"], "module")
    if not isinstance(soc["chips"], list) or text(part["chip"], "chip") not in soc["chips"]:
        fail("Module chip not admitted for target")
    expect(board, "io_mv", 3300)
    expect(board, "xtal_mhz", 40)
    expect(sdk, "IDF_TARGET", target)
    expect(sdk, "IDF_TARGET_" + target.upper(), True)
    expect(sdk, "IDF_TARGET_ARCH", text(soc["arch"], "arch"))
    expect(sdk, "XTAL_FREQ", board["xtal_mhz"])
    expect(sdk, "PM_ENABLE", False)
    minimum, maximum, revisions = revision_window(target, soc["revision"], sdk)
    interfaces = silicon_interfaces(soc["interfaces"], sdk)
    caps = soc["caps"]
    obj(caps, {"SOC_CPU_CORES_NUM", "SOC_GPIO_PIN_COUNT", "SOC_HP_I2C_NUM",
               "SOC_UART_HP_NUM", "SOC_SPI_PERIPH_NUM", "SOC_LEDC_CHANNEL_NUM"},
        context="SoC capabilities")
    for key, value in caps.items():
        expect(sdk, key, number(value, 1, 64, key))

    count = caps["SOC_GPIO_PIN_COUNT"]
    pins = pin_list(board, "header_pins", count)
    reserved = set(pin_list(board, "console", count))
    for key in ("strap", "usb", "flash_psram"):
        reserved.update(pin_list(soc, key, count))
    if board["rgb_led"] is not None:
        reserved.add(number(board["rgb_led"], 0, count - 1, "rgb_led"))
    if not pins or reserved.intersection(pins):
        fail("header_pins includes reserved pads or is empty")
    rtc = pin_list(soc, "rtc", count)
    for key in ("RTC_CLK_SRC_EXT_CRYS", "RTC_CLK_SRC_EXT_OSC"):
        if sdk.get(key) and set(pins).intersection(rtc):
            fail(f"{key} conflicts with reviewed header_pins")
    for flag in ("ESP_CONSOLE_UART", "ESP_CONSOLE_UART_CUSTOM"):
        if type(sdk.get(flag)) is not bool:
            fail(f"Missing or invalid {flag}")
    expect(sdk, "ESP_CONSOLE_UART_NUM", 0 if sdk["ESP_CONSOLE_UART"] else -1)
    if sdk["ESP_CONSOLE_UART_CUSTOM"] and not sdk["ESP_CONSOLE_UART"]:
        fail("ESP_CONSOLE_UART_CUSTOM without ESP_CONSOLE_UART")
    for key in ("ESP_CONSOLE_UART_TX_GPIO", "ESP_CONSOLE_UART_RX_GPIO"):
        if sdk["ESP_CONSOLE_UART_CUSTOM"]:
            number(sdk.get(key), -1, count - 1, key)
        if sdk.get(key) in pins:
            fail(f"{key} conflicts with header_pins")

    req = data["requires"]
    obj(req, {"cores", "tick_hz", "psram"}, context="requires")
    cores = number(sdk.get("FREERTOS_NUMBER_OF_CORES"), 1, caps["SOC_CPU_CORES_NUM"],
                   "FREERTOS_NUMBER_OF_CORES")
    expect(sdk, "FREERTOS_UNICORE", cores == 1)
    expect(sdk, "FREERTOS_SMP", False)
    tick = number(sdk.get("FREERTOS_HZ"), 1, 1000, "FREERTOS_HZ")
    expect(req, "cores", cores)
    expect(req, "tick_hz", tick)
    max_cpu = number(soc["max_cpu_mhz"], 1, 240, "max_cpu_mhz")
    cpu = number(sdk.get("ESP_DEFAULT_CPU_FREQ_MHZ"), 1, max_cpu, "ESP_DEFAULT_CPU_FREQ_MHZ")
    if target == "esp32s3" and (sdk.get("ESPTOOLPY_OCT_FLASH") or sdk.get("ESPTOOLPY_FLASHMODE_OPI")):
        fail("Reviewed S3 modules require quad flash")
    capacity = number(part["flash_mb"], 1, 16, "flash_mb")
    flash = text(sdk.get("ESPTOOLPY_FLASHSIZE"), "ESPTOOLPY_FLASHSIZE")
    if not re.fullmatch(r"(1|2|4|8|16)MB", flash) or int(flash[:-2]) > capacity:
        fail("ESPTOOLPY_FLASHSIZE exceeds module or is unsupported")
    psram_mb = number(part["psram_mb"], 0, 8, "psram_mb")
    psram = sdk.get("SPIRAM", None if target in ("esp32", "esp32s3") else False)
    if type(psram) is not bool or psram != bool(psram_mb):
        fail("SPIRAM selection conflicts with module")
    expect(req, "psram", psram)
    if psram:
        expect(sdk, "SPIRAM_BOOT_INIT", True)
        expect(sdk, "SPIRAM_MODE_OCT", True)
        if sdk.get("SPIRAM_IGNORE_NOTFOUND"):
            fail("SPIRAM_IGNORE_NOTFOUND conflicts with required PSRAM")
    if "watchdog" in data:
        expect(sdk, "ESP_TASK_WDT_EN", True)
        expect(sdk, "ESP_TASK_WDT_INIT", True)
    return (Board(part["chip"], part["module"], board["pcb"], capacity, psram_mb,
                  board["xtal_mhz"], board["io_mv"], pins),
            Runtime(soc["arch"], cores, tick, psram, cpu, int(flash[:-2]),
                    minimum, maximum, revisions, sdk["PM_ENABLE"], interfaces))
