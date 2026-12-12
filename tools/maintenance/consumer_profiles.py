"""Reviewed source SDK consumer configurations and execution domains."""

from dataclasses import dataclass
from pathlib import Path

CONSUMER_POLICY = "nexus-sdk-consumers-v37"
DEFAULT_CONSUMER_PACKAGES = ("stm32f4",)
FULL_CONSUMER_PACKAGES = ("stm32f1", *DEFAULT_CONSUMER_PACKAGES,
                          "gd32f403", "gd32f4xx")
BASE_CONSUMERS = (("native", False, "native"), ("stm32", True, "stm32"))
MODERN_CONSUMERS = ()
SELECTED_CONSUMERS = (
    ('f407 frames',
     'cmake/package/verification/io_evolution/f407zg-eth-frames.toml',
     'ethernet-frames'),
    ('native time pair',
     'cmake/package/verification/io_evolution/native-time-pair.toml',
     'native-time-pair'),
    ('native time empty',
     'cmake/package/verification/io_evolution/native-time-empty.toml',
     'native-time-empty'),
    ('f407 i2s2 slave tx',
     'tools/configure/assemblies/sky-i2s2-slave-tx.toml',
     'f407-i2s2-slave-tx'),
)


@dataclass(frozen=True)
class ServiceConsumer:
    """An exact additional consumer, with explicit execution/image domains."""

    name: str
    assembly: str
    domain: str
    arm: bool
    scenario: str = "common_services"


@dataclass(frozen=True)
class EEPROMConsumer:
    """One public application, with wiring supplied by the selected board."""

    package: str
    part: str
    assembly: str
    board: str | None = None

    @property
    def arm(self):
        return self.package != "native"

    @property
    def name(self):
        return self.part + " at24c02"


EEPROM_DIRECTORY = "cmake/package/verification/at24c02"
EEPROM_SOURCES = ("CMakeLists.txt", "application.c", "application.h", "main.c", "main.cpp")
EEPROM_CONSUMERS = (
    EEPROMConsumer("stm32f1", "STM32F103RBT6", EEPROM_DIRECTORY + "/f103rb.toml",
                   "tests/integration/assemblies/stm32f1_buses/board/board.json"),
    EEPROMConsumer("stm32f4", "STM32F407ZGT6", EEPROM_DIRECTORY + "/f407zg.toml"),
    EEPROMConsumer("gd32f403", "GD32F403ZET6",
                   "boards/gd32f403z_eval/assemblies/eeprom-read.toml"),
    EEPROMConsumer("gd32f4xx", "GD32F470ZGT6", EEPROM_DIRECTORY + "/f470zg.toml",
                   "tests/integration/assemblies/gd32f4xx_startup/board/board.json"),
    EEPROMConsumer("native", "NATIVE_MODEL", EEPROM_DIRECTORY + "/native.toml",
                   EEPROM_DIRECTORY + "/native/board.json"),
)


SERVICE_CONSUMERS = (
    ServiceConsumer("native services", "native.toml", "native-services", False),
    ServiceConsumer("f407 services", "f407.toml", "arm-services", True),
    ServiceConsumer("native secure services", "native/assembly.toml",
                    "native-secure", False, "secure_services"),
    ServiceConsumer("f407 secure services", "f407/assembly.toml",
                    "arm-secure", True, "secure_services"),
    ServiceConsumer("native tmp117", "native.toml", "native-device", False,
                    "device_tmp117"),
    ServiceConsumer("f407 tmp117", "f407.toml", "arm-device", True,
                    "device_tmp117"),
    ServiceConsumer("f407 smbus packet pec", "f407.toml", "arm-smbus", True,
                    "smbus"),
    ServiceConsumer("f407 image window", "assembly.toml", "arm-image", True,
                    "image_window"),
    ServiceConsumer("f407 loaned rx", "f407.toml", "arm-loaned-rx", True,
                    "loaned_rx"),
    ServiceConsumer("native mcuboot control", "native.toml", "native-boot-control",
                    False, "mcuboot_control"),
    ServiceConsumer("f407 mcuboot control", "f407.toml", "arm-boot-control",
                    True, "mcuboot_control"),
    ServiceConsumer("f407 mcuboot boot", "assembly.toml", "arm-boot", True,
                    "mcuboot_boot"),
    ServiceConsumer("f405zg family", "f405zg.toml", "arm-family-f405zg", True,
                    "f4_family"),
    ServiceConsumer("f415zg family", "f415zg.toml", "arm-family-f415zg", True,
                    "f4_family"),
    ServiceConsumer("f417zg family", "f417zg.toml", "arm-family-f417zg", True,
                    "f4_family"),
    ServiceConsumer("f411re family", "f411re.toml", "arm-family-f411re", True,
                    "f4_family"),
    ServiceConsumer("f446ze family", "f446ze.toml", "arm-family-f446ze", True,
                    "f4_family"),
    ServiceConsumer("f479ni family", "f479ni.toml", "arm-family-f479ni", True,
                    "f4_family"),
    *(ServiceConsumer(f"{part} gpio", f"{part}-gpio.toml",
                       f"arm-gpio-{part}", True, "f4_gpio")
      for part in ("f407zg", "f479ni")),
    *(ServiceConsumer(f"{part} power", f"{part}-provision-empty.toml",
                       f"arm-power-{part}", True, "f4_power")
      for part in ("f411re", "f446ze", "f479ni")),
    ServiceConsumer("f415zg crypto", "f415zg.toml", "arm-crypto-f415zg", True,
                    "f4_crypto"),
    ServiceConsumer("f417zg crypto", "f417zg.toml", "arm-crypto-f417zg", True,
                    "f4_crypto"),
    ServiceConsumer("f415zg crypto dma", "f415zg-dma.toml",
                    "arm-crypto-dma-f415zg", True, "f4_crypto"),
    ServiceConsumer("f417zg crypto dma", "f417zg-dma.toml",
                    "arm-crypto-dma-f417zg", True, "f4_crypto"),
    ServiceConsumer("f479ni sdram", "f479ni-sdram.toml", "arm-sdram-f479ni", True,
                    "f4_sdram"),
    ServiceConsumer("f479ni qspi", "f479ni-qspi.toml", "arm-qspi-f479ni", True,
                    "f4_qspi"),
    ServiceConsumer("f479ni qspi dma", "f479ni-qspi-dma.toml",
                    "arm-qspi-dma-f479ni", True, "f4_qspi"),
    ServiceConsumer("f479ni qspi quad", "f479ni-qspi-quad.toml",
                    "arm-qspi-quad-f479ni", True, "f4_qspi"),
    ServiceConsumer("f479ni qspi quad dma", "f479ni-qspi-quad-dma.toml",
                    "arm-qspi-quad-dma-f479ni", True, "f4_qspi"),
    ServiceConsumer("f479ni qspi mapped cpu", "f479ni-qspi-map.toml",
                    "arm-qspi-mapped-f479ni", True, "f4_qspi_mapped"),
    ServiceConsumer("f407 sd37 dma", "sd37-dma.toml",
                    "arm-sdio-hs-sd37", True, "f4_sdio_hs"),
    ServiceConsumer("f407 mmc37 irq", "mmc37-irq.toml",
                    "arm-sdio-hs-mmc37", True, "f4_sdio_hs"),
    ServiceConsumer("f407 capture frames", "ve-frames-raw.toml",
                    "arm-capture-frames-f407", True, "f4_capture_audio"),
    ServiceConsumer("f479ni graphics", "combined.toml", "arm-graphics-f479ni", True,
                    "f4_graphics"),
    ServiceConsumer("f479ni image", "image-only.toml", "arm-image-f479ni", True,
                    "f4_graphics"),
    ServiceConsumer("f479ni graphics sdram", "combined.toml",
                    "arm-graphics-sdram-f479ni", True, "f4_graphics_sdram"),
    *(ServiceConsumer(f"{part} sai {role}", f"{part}-{role}.toml",
                       f"arm-sai-{part}-{role}", True, "f4_sai")
      for part in ("f446ze", "f479ni") for role in ("master", "slave")),
    *(ServiceConsumer(f"{part} {slice_name} {role} blocks",
                       f"{part}-{slice_name}-{role}-blocks.toml",
                       f"arm-{slice_name}-{part}-{role}-blocks", True, "f4_sai")
      for part, slice_name in (("f446ze", "sai2"), ("f479ni", "sparse"))
      for role in ("master", "slave")),
    ServiceConsumer("native common components", "native.toml",
                    "native-common-components", False, "common_components"),
    ServiceConsumer("f407 common components", "f407.toml",
                    "arm-common-components", True, "common_components"),
    ServiceConsumer("f407 pwm adc finite", "finite.toml",
                    "arm-pwm-adc-finite", True, "f4_pwm_adc"),
    ServiceConsumer("f407 pwm adc loop", "control.toml",
                    "arm-pwm-adc-loop", True, "f4_pwm_adc_loop"),
    ServiceConsumer("native smart components", "native.toml",
                    "native-smart-components", False, "smart_components"),
    ServiceConsumer("f407 smart components", "f407.toml",
                    "arm-smart-components", True, "smart_components"),
    ServiceConsumer("f407 mcuboot swap", "assembly.toml",
                    "arm-boot-swap", True, "mcuboot_swap"),
    ServiceConsumer("f407 freertos stop", "stop.toml",
                    "arm-freertos-stop", True, "f4_freertos_stop"),
    ServiceConsumer("native foc composition", "native.toml",
                    "native-foc-control", False, "foc_control"),
    ServiceConsumer("f407 foc composition", "f407.toml",
                    "arm-foc-control", True, "foc_control"),
    *(ServiceConsumer(f"f407 power stage {mode}", f"{mode}.toml",
                       f"arm-power-stage-{mode}", True, "f4_power_stage")
      for mode in ("pair", "tdm", "dc")),
)
F103RB_CONSUMER = ServiceConsumer("f103rb family", "f103rb-baremetal.toml",
                                  "arm-family-f103rb", True, "f1_family")
NATIVE_TIME_SMOKES = frozenset({"native-time-pair", "native-time-empty"})
REFERENCE_SCENARIO_DIRECTORIES = {
    "f1_family": "assemblies/stm32f1_family",
    "f4_capture_audio": "assemblies/f407_capture_audio",
    "f4_crypto": "assemblies/stm32f4_crypto",
    "f4_family": "assemblies/stm32f4_family",
    "f4_freertos_stop": "kernels/f407_freertos_stop",
    "f4_gpio": "assemblies/stm32f4_family",
    "f4_graphics": "assemblies/stm32f4_graphics",
    "f4_graphics_sdram": "assemblies/stm32f4_graphics_sdram",
    "f4_power": "assemblies/stm32f4_power",
    "f4_power_stage": "assemblies/f407_power_stage",
    "f4_pwm_adc": "assemblies/f407_pwm_adc",
    "f4_pwm_adc_loop": "assemblies/f407_pwm_adc_loop",
    "f4_qspi": "assemblies/stm32f4_qspi",
    "f4_qspi_mapped": "assemblies/stm32f4_qspi",
    "f4_sai": "assemblies/stm32f4_sai",
    "f4_sdio_hs": "assemblies/stm32f4_sdio_hs",
    "f4_sdram": "assemblies/stm32f4_sdram",
}


def selected_domain(specification):
    """Classify reviewed host-time or F4 consumers by their exact identity."""
    if tuple(specification) not in SELECTED_CONSUMERS:
        raise ValueError("Selected consumer differs from the reviewed plan")
    return ("native-time" if specification[2] in NATIVE_TIME_SMOKES
            else "arm-provider")


def consumer_plan(packages=DEFAULT_CONSUMER_PACKAGES, *, host_support=True):
    """Select one ordered consumer plan from the exported packages and host support."""
    # Preserve small single-vendor plans. Every GD32 profile exercises its
    # exact MCU and the same application on every other exported family.
    cross_vendor = bool({"gd32f403", "gd32f4xx"}.intersection(packages))
    f4 = "stm32f4" in packages
    return (tuple(("base", item) for item in BASE_CONSUMERS
                  if (f4 if item[1] else host_support))
            + tuple(("modern", item) for item in MODERN_CONSUMERS if f4)
            + tuple(("selected", item) for item in SELECTED_CONSUMERS
                    if (host_support if item[2] in NATIVE_TIME_SMOKES else f4))
            + tuple(("services", item) for item in SERVICE_CONSUMERS
                    if (f4 if item.arm else host_support))
            + ((("services", F103RB_CONSUMER),) if "stm32f1" in packages else ())
            + tuple(("at24c02", item) for item in EEPROM_CONSUMERS
                    if cross_vendor and (host_support if item.package == "native"
                                         else item.package in packages)))


def service_directory(sdk, specification):
    """Use the owned integration fixture or the SDK-specific public composition."""
    scenario = specification.scenario
    if scenario in REFERENCE_SCENARIO_DIRECTORIES:
        return Path(sdk) / "tests/integration" / REFERENCE_SCENARIO_DIRECTORIES[scenario]
    return Path(sdk) / "cmake/package/verification" / scenario
