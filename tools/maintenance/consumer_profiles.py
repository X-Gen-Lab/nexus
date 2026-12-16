"""Reviewed source SDK consumer configurations and execution domains."""

from collections import defaultdict
from dataclasses import dataclass
from pathlib import Path, PureWindowsPath

CONSUMER_POLICY = "nexus-sdk-consumers-v40"
DEFAULT_CONSUMER_PACKAGES = ("stm32f4",)
FULL_CONSUMER_PACKAGES = ("stm32f1", *DEFAULT_CONSUMER_PACKAGES,
                          "gd32f403", "gd32f4xx")
BASE_CONSUMERS = (("native", False, "native"), ("stm32", True, "stm32"))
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
    ServiceConsumer("native motor duty", "native.toml",
                    "native-motor-control", False, "motor_control"),
    ServiceConsumer("f407 motor duty", "f407.toml",
                    "arm-motor-control", True, "motor_control"),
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


def service_requires_retention(specification, controllers=()):
    """Component-only probes must stay free of hardware bindings."""
    if specification.scenario in {"common_components", "smart_components",
                                  "foc_control", "motor_control"}:
        if controllers not in ((), []):
            raise ValueError("Unexpected controllers in " + specification.name)
        return False
    return specification.arm and specification.scenario not in {"image_window", "mcuboot_control"}


def base_assembly(arm):
    """Keep the two public C and C++ smoke configurations in the reviewed plan."""
    return ("tools/configure/assemblies/sky-baremetal.toml" if arm else
            "tests/support/native/assemblies/native.toml")


def consumer_name(kind, specification):
    """Use the same public name for selection and execution reports."""
    if kind in {"services", "at24c02"}:
        return specification.name
    if kind == "selected":
        return "selected " + specification[0]
    return specification[0]


def consumer_plan(packages=DEFAULT_CONSUMER_PACKAGES, *, host_support=True):
    """Select one ordered consumer plan from the exported packages and host support."""
    # Preserve small single-vendor plans. Every GD32 profile exercises its
    # exact MCU and the same application on every other exported family.
    cross_vendor = bool({"gd32f403", "gd32f4xx"}.intersection(packages))
    f4 = "stm32f4" in packages
    return (tuple(("base", item) for item in BASE_CONSUMERS
                  if (f4 if item[1] else host_support))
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


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _command_success(command):
    index, phase = command["consumer_index"], command["phase_index"]
    _require(type(index) is int and type(phase) is int, "invalid consumer command index")
    stem = f"command-{index:02}-{phase:02}"
    receipt = PureWindowsPath(command["receipt"])
    _require(command["log"] == stem + ".log" and len(receipt.parts) == 3
             and receipt.parts[0] == stem + ".attempts" and receipt.parts[1] != ".."
             and receipt.name == "receipt.json", "wrong consumer command log or receipt")
    _require(command["outcome"] == "completed" and command["withdrawal_complete"] is True
             and all(type(command[k]) is int and command[k] == 0 for k in ("exit_code", "child_returncode"))
             and all(type(command[k]) is int for k in ("started_ns", "finished_ns"))
             and 0 < command["started_ns"] < command["finished_ns"] and command["receipt"]
             and isinstance(command["argv"], list) and command["argv"]
             and all(isinstance(arg, str) and arg for arg in command["argv"]), "incomplete command evidence")


def check_commands(commands, runtime):
    for index, command in enumerate(commands):
        _command_success(command)
        _require(type(command["phase_index"]) is int and command["phase_index"] == index,
                 "missing or repeated consumer phase")
    programs = {PureWindowsPath(c["argv"][0]).name.removesuffix(".exe")
                for c in commands if len(c["argv"]) == 1}
    phases = [c["argv"][:2] for c in commands[:3]]
    _require(phases == [["git", "init"], ["cmake", "-S"], ["cmake", "--build"]]
             and runtime <= programs, "consumer missing configure, build or runtime observation")


def _command_inputs(commands, report, name, kind, assembly, native, binaries):
    """Check historical path labels without opening the original workspace."""
    prefix = PureWindowsPath(report["prefix"]).as_posix()
    sdk = prefix + "/share/nexus/src"
    directory = prefix.rsplit("/", 1)[0] + "/" + name
    source, build = directory + " source", directory + " build"
    if kind == "services":
        selected = source + "/assembly.toml"
    elif kind == "at24c02":
        selected = source + "/" + assembly
    else:
        selected = sdk + "/" + assembly
    init, configure, compile_command = [
        [arg.replace("\\", "/") for arg in c["argv"]] for c in commands[:3]]
    options = {"-DCMAKE_BUILD_TYPE=Release", "-DNexus_DIR=" + prefix + "/lib/cmake/Nexus",
               "-DNEXUS_ASSEMBLY_FILE=" + selected,
               "-DNEXUS_EXPECTED_SOURCE_REVISION=" + report["source_revision"],
               "-DNEXUS_TEST_SUPPORT=ON" if native else
               "-DCMAKE_TOOLCHAIN_FILE=" + sdk + "/cmake/toolchains/arm-gcc.cmake"}
    if kind != "at24c02":
        options.update(("-DNEXUS_BUILD_TESTS=OFF", "-DNEXUS_BUILD_WORKLOAD=OFF"))
    _require(init == ["git", "init", "--quiet", source]
             and configure[:7] == ["cmake", "-S", source, "-B", build, "-G", "Ninja"]
             and len(configure[7:]) == len(options) and set(configure[7:]) == options
             and compile_command == ["cmake", "--build", build, "--parallel", "1", "--target", *sorted(binaries)],
             "wrong SDK consumer source, assembly or target " + name)
    if native:
        paths = {PureWindowsPath(c["argv"][0]).as_posix() for c in commands[3:] if len(c["argv"]) == 1}
        _require(paths == {build + "/bin/" + target for target in binaries}, "wrong Native executable")
    return build, selected


def _image_commands(commands, kind, image, native, build, binaries):
    """Match each runtime, retention and symbol observation to its recorded ELF."""
    from tools.evidence.common import sha256_value

    pending = iter(command["argv"] for command in commands[3:])
    copies = [image["images"][lang] for lang in ("c", "cpp")] if kind == "at24c02" else [image]
    for copy, target in zip(copies, sorted(binaries), strict=True):
        files = copy
        if kind == "services":
            files = copy["inputs"]
        elif kind == "selected" and not native:
            files = copy["artifacts"]
        elf = files["elf"]
        sha256_value(elf["sha256"])
        path = elf["path"]
        expected = build + "/bin/" + target + ("" if native else ".elf")
        _require(PureWindowsPath(path).as_posix() == expected, "wrong consumer ELF")
        if native:
            _require(next(pending, None) == [path], "wrong runtime image")
        else:
            resources = copy["resources.json" if kind == "at24c02" else "resources"]
            sha256_value(resources["sha256"])
            retention = copy["retention"]
            # A service without a provider has no retention report.
            if kind != "services" or retention is not None:
                sha256_value(retention["sha256"])
                argv = next(pending, [])
                output = argv.index("--output") if "--output" in argv else len(argv)
                _require(len(argv) >= 7 and PureWindowsPath(argv[2]).name == "retention.py"
                         and argv[3:5] == ["--elf", path]
                         and argv[output:output + 2] == ["--output", retention["path"]],
                         "wrong retention observation")
        if native or kind != "selected":
            argv = next(pending, [])
            nm = "nm" if native else "arm-none-eabi-nm"
            _require(argv and argv[0] == nm and "--defined-only" in argv and argv[-1] == path,
                     "wrong symbol observation")
    _require(next(pending, None) is None, "extra image observation")


def _base_products(record, build, native):
    """Match both language outputs to the original configure/build paths."""
    from tools.evidence.common import sha256_value

    def check(files, expected):
        _require(isinstance(files, dict) and files.keys() == expected.keys(),
                 "incomplete base SDK inputs or products")
        for key, name in expected.items():
            observed = files[key]
            _require(PureWindowsPath(observed["path"]).as_posix() == build + "/" + name
                     and type(observed["size"]) is int and observed["size"] > 0,
                     "wrong base SDK file " + name)
            sha256_value(observed["sha256"])

    image = record.get("base_image", {})
    check(image.get("inputs"), {"resolved": "nexus/generated/resolved.json",
                                "compile_commands": "compile_commands.json"})
    _require(set(image.get("images", {})) == {"c", "cpp"}, "missing base language")
    for language, files in image["images"].items():
        binary = "bin/installed_" + language
        expected = ({"elf": binary} if native else
                    {ext: binary + "." + ext for ext in ("elf", "bin", "map", "resources.json")})
        check(files, expected)


def require_full_consumers(report, sdk):
    """Require software-only success for the complete installed SDK profile."""
    profile = report["profile"]
    _require(type(report["schema_version"]) is int and report["schema_version"] == 1
             and report["kind"] == "source_sdk_consumer_verification"
             and report.get("consumer_policy") == CONSUMER_POLICY
             and report["status"] == "passed" and report["scope"] == "full-consumers"
             and report["physical_status"] == "not_executed" and profile == sdk["profile"]
             and profile["host_support"] is True
             and sorted(profile["packages"]) == sorted(FULL_CONSUMER_PACKAGES),
             "expected the complete SDK software consumer plan")


def consumer_rows(report, sdk):
    """Check a full SDK report against its parsed manifest and the reviewed plan.

    Report paths are historical labels. Callers separately bind source, bytes
    and verification receipts before publishing or accepting these rows.
    """
    from tools.evidence.common import sha256_value

    require_full_consumers(report, sdk)
    commands = defaultdict(list)
    for command in report["commands"]:
        index = command["consumer_index"]
        _require(type(index) is int, "invalid command index")
        commands[index].append(command)
    plan = consumer_plan(report["profile"]["packages"], host_support=True)
    _require(set(commands) == set(range(len(plan) + 1)) and
             len({c["receipt"] for c in report["commands"]}) == len(report["commands"]),
             "missing or reused consumer evidence")
    checks = commands.pop(0)
    _require(all(type(c["phase_index"]) is int for c in checks)
             and [c["phase_index"] for c in checks] == [0, 1, len(report["commands"]) - 1],
             "missing SDK verification")
    for command in checks:
        _command_success(command)
        argv = command["argv"]
        _require(len(argv) == 5 and argv[1] == "-B" and argv[3] == "--verify"
                 and PureWindowsPath(argv[2]).as_posix() ==
                 PureWindowsPath(argv[4]).as_posix() + "/cmake/package/package_source_sdk.py",
                 "expected package verification")
        if command["phase_index"]:
            _require(PureWindowsPath(argv[4]).as_posix() ==
                     PureWindowsPath(report["prefix"]).as_posix() + "/share/nexus/src",
                     "wrong relocated SDK verification")
    images = {"selected_image": [], "service_image": [], "eeprom_image": []}
    result = []
    for index, ((kind, spec), record) in enumerate(zip(plan, report["consumers"], strict=True), 1):
        name = consumer_name(kind, spec)
        _require(type(record["consumer_index"]) is int and record["consumer_index"] == index
                 and record["name"] == name and record["status"] == "passed"
                 and record.get("physical_status", "not_executed") == "not_executed", "wrong consumer " + name)
        if kind == "base":
            native, binaries = not spec[1], {"installed_c", "installed_cpp"}
            assembly = base_assembly(spec[1])
        else:
            field = {"selected": "selected_image", "services": "service_image",
                     "at24c02": "eeprom_image"}[kind]
            image = record[field]
            images[field].append(image)
            if kind == "selected":
                native, binaries = selected_domain(spec) == "native-time", {"installed_selected"}
                assembly = spec[1]
                _require(image["name"] == spec[0], "selected image")
                actual = image["assembly"]
                inputs = image
            else:
                native = not spec.arm
                binaries = {"installed_services"} if kind == "services" else {"eeprom_c", "eeprom_cpp"}
                _require(image["name"] == name and image["runtime_executed"] is native, "runtime mismatch")
                inputs = image["inputs"]
                if kind == "services":
                    assembly = (service_directory(Path("."), spec) / spec.assembly).as_posix()
                    _require(image["domain"] == spec.domain, "service observation")
                    _require((image["retention"] is not None) == service_requires_retention(spec),
                             "unexpected or missing service retention " + name)
                else:
                    assembly = spec.assembly
                    _require(image["part"] == spec.part and set(image["images"]) == {"c", "cpp"}, "EEPROM image")
                key = "assembly" if kind == "services" else assembly
                actual = inputs[key]["path"]
                _require(inputs[key]["sha256"] == sdk["files_sha256"][assembly], "assembly identity")
            sha256_value(inputs["resolved"]["sha256"])
            if kind != "selected" or native:
                _require(inputs["sdk_manifest"]["sha256"] == report["manifest"]["sha256"], "image SDK")
                _require(image["status"] == "passed" and image["physical_status"] == "not_executed",
                         "unexpected image qualification")
            else:
                _require(image.get("physical_status", "not_executed") == "not_executed"
                         and image.get("status", "passed") == "passed"
                         and image.get("runtime_executed", False) is False, "unexpected ARM execution")
        assembly_sha = sha256_value(sdk["files_sha256"][assembly])
        check_commands(commands[index], binaries if native else set())
        build, selected = _command_inputs(commands[index], report, name, kind, assembly, native, binaries)
        if kind == "base":
            _require(len(commands[index]) == (5 if native else 3), "unexpected base observations")
            _base_products(record, build, native)
        else:
            _require(PureWindowsPath(actual).as_posix() == selected
                     and PureWindowsPath(inputs["resolved"]["path"]).as_posix() ==
                     build + "/nexus/generated/resolved.json", "wrong SDK consumer image inputs")
            _image_commands(commands[index], kind, image, native, build, binaries)
        result.append({"name": name, "kind": kind, "commands": len(commands[index]),
                       "scope": "native_executed" if native else "arm_linked",
                       "assembly": assembly, "assembly_sha256": assembly_sha,
                       "physical_status": "not_executed"})
    for field, values in images.items():
        _require(values == report[field + "s"], "inconsistent image list")
    return result
