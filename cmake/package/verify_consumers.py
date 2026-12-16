#!/usr/bin/env python3
"""Verify independent consumers of an existing publishable source SDK prefix."""
import argparse
import concurrent.futures
import gzip
import json
import re
import shlex
import os
from pathlib import Path, PurePosixPath
import shutil
import signal
import sys
import tarfile
import tempfile
import threading
import tomllib

if __name__ == "__main__":
    sys.dont_write_bytecode = True

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.configure.metadata import load_policy  # noqa: E402
from tools.dev import process  # noqa: E402
from tools.evidence.common import atomic_json, file_identity, regular_file  # noqa: E402
from tools.maintenance.consumer_profiles import (BASE_CONSUMERS, CONSUMER_POLICY, EEPROM_CONSUMERS,
                                     EEPROM_DIRECTORY, EEPROM_SOURCES,
                                     EEPROMConsumer, F103RB_CONSUMER,
                                     FULL_CONSUMER_PACKAGES,
                                     SELECTED_CONSUMERS, SERVICE_CONSUMERS,
                                     ServiceConsumer, base_assembly, consumer_name,
                                     consumer_plan, service_directory, service_requires_retention,
                                     selected_domain, NATIVE_TIME_SMOKES)  # noqa: E402




def clean_environment():
    environment = os.environ.copy()
    for name in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "OBJC_INCLUDE_PATH",
                 "CMAKE_INCLUDE_PATH", "CMAKE_LIBRARY_PATH", "LIBRARY_PATH"):
        environment.pop(name, None)
    return environment


def native_model_composition(sdk, canonical):
    """Admit only model controls and canonical inputs from a verified host SDK."""
    sdk = Path(sdk)
    identity = json.loads(regular_file(sdk / ".nexus-source-sdk.json").read_text())
    if identity.get("profile", {}).get("host_support") is not True:
        raise ValueError("Native model controls require explicit SDK host support")
    files = identity.get("files_sha256", {})
    directory = sdk / "tests/support/native/include"
    controls = tuple(directory / "nexus/io/native" / name for name in
                     ("model.h", "rtc_lptim_model.h", "spi_dma_model.h"))
    for path in (*controls, *canonical):
        path = regular_file(path)
        if files.get(path.relative_to(sdk).as_posix()) != file_identity(path)["sha256"]:
            raise ValueError("Native model canonical payload identity differs")
    return (directory,)


def private_compile_inputs(entry, sdk, extra_private=(), *,
                           composition_includes=(), public_includes=()):
    """Audit actual compiler options against canonical Nexus source boundaries.

    Kernel PUBLIC headers remain valid. F407 SoC APIs live only below the
    maintained soc/stm32/stm32f4/include subtree. Component APIs live below
    their categorized package's include/nexus directory; package roots and
    implementation directories remain private.
    """
    arguments = entry.get("arguments")
    if arguments is None:
        command = entry.get("command")
        if (not isinstance(command, str) or not command.strip() or
                re.search(r"[$`\r\n;|&<>]", command)):
            raise ValueError("Compiler command requires explicit shell expansion")
        arguments = shlex.split(command)
    if (not isinstance(arguments, list) or not arguments or
            any(not isinstance(item, str) for item in arguments)):
        raise ValueError("Malformed public compiler arguments")
    if re.match(r"[A-Za-z_][A-Za-z0-9_]*=", arguments[0]):
        raise ValueError("Compiler environment requires explicit expansion")
    if Path(arguments[0]).name in {"sh", "bash", "dash", "zsh", "ksh",
                                   "csh", "fish", "cmd", "cmd.exe", "env",
                                   "powershell", "powershell.exe", "pwsh"}:
        raise ValueError("Shell compiler wrappers require explicit expansion")
    if any(item.startswith("@") for item in arguments):
        raise ValueError("Response compiler options require explicit expansion")
    arguments = list(arguments[1:])
    roots = {Path(sdk).resolve(), Path(__file__).resolve().parents[2]}
    composition_includes = {Path(path) for path in composition_includes}
    public_includes = {Path(path).resolve() for path in public_includes}

    def private_path(value, *, include_directory=False):
        if not value or value.startswith(("=", "$SYSROOT")):
            raise ValueError("Include path requires explicit expansion")
        path = Path(value)
        if composition_includes and not include_directory:
            if not path.is_absolute() or path != path.resolve():
                raise ValueError(
                    "Forced composition input requires a canonical absolute path")
        if not path.is_absolute():
            if not entry.get("directory"):
                raise ValueError("Relative include path requires compile directory")
            path = Path(entry["directory"]) / path
        declared_path = path
        path = path.resolve()
        if include_directory and path in public_includes and path.is_dir():
            return False
        if any(path.is_relative_to(root.resolve()) for root in extra_private):
            return True
        for root in roots:
            if not path.is_relative_to(root):
                continue
            relative = path.relative_to(root)
            parts = relative.parts
            if (include_directory and path == declared_path and
                    path == Path(sdk).resolve() / "tests/support/native/include"
                    and path in composition_includes and path.is_dir()):
                return False
            if (not parts or parts[0] in {"drivers", "tests"} or
                    {"vendors", "private"}.intersection(parts)):
                return True
            if (parts[0] == "soc" and
                    parts[:4] != ("soc", "stm32", "stm32f4", "include")):
                return True
            if parts[0] == "platform":
                return not (include_directory and len(parts) in {2, 3} and
                            parts[-1] == "include" and (path / "nexus").is_dir())
            if parts[0] == "components":
                if parts[:3] == ("components", "algorithms", "include"):
                    return not (root / "components/algorithms/include/nexus/algorithms").is_dir()
                # The canonical common-services composition owns this exact
                # lwIP storage profile. Forced inputs and aliases stay private.
                if (include_directory and path == declared_path and
                        parts == ("components", "protocols", "network", "port")
                        and path in composition_includes and path.is_dir()):
                    return False
                if len(parts) < 4 or parts[3] != "include":
                    return True
                package = root.joinpath(*parts[:3])
                if not (package / "include/nexus").is_dir():
                    return True
        return False

    def operand():
        if arguments and arguments[0] == "-Xpreprocessor":
            arguments.pop(0)
        if not arguments:
            raise ValueError("Missing public compiler option operand")
        return arguments.pop(0)

    paths = ("-include-pch", "-isystem", "-iquote", "-idirafter",
             "-include", "-imacros", "-I")
    while arguments:
        argument = arguments.pop(0)
        if argument == "-Xpreprocessor":
            arguments.insert(0, operand())
            continue
        if argument.startswith("-Wp,"):
            arguments[:0] = argument[4:].split(",")
            continue
        if argument.startswith("@"):
            raise ValueError("Response compiler options require explicit expansion")
        if argument.startswith(("-iprefix", "-iwithprefix", "-isysroot",
                                "--sysroot", "-imultilib", "-isystem-after",
                                "-include-pth", "-Xclang", "-internal-isystem",
                                "-internal-externc-isystem")):
            raise ValueError("Include search prefix requires explicit expansion")
        if argument in {"-c", "-o", "-MF", "-MT", "-MQ", "-x"}:
            operand()
            continue
        if argument == "-D" or argument.startswith("-D"):
            definition = operand() if argument == "-D" else argument[2:]
            if definition.split("=", 1)[0].startswith(("STM32", "GD32")):
                return True
            continue
        for option in paths:
            if argument == option or argument.startswith(option):
                value = operand() if argument == option else argument[len(option):]
                if private_path(value, include_directory=option in {
                        "-I", "-isystem", "-iquote", "-idirafter"}):
                    return True
                break
    return False


def prepare_consumer(prefix, directory, name, run_checked, *, fixture=False,
                     arm=False, chip="stm32", expected_revision=None,
                     version=None, contracts=False):
    """One public consumer template shared by qualification and boundary tests."""
    prefix = Path(prefix)
    sdk = prefix / "share/nexus/src"
    if chip not in {"native", "stm32"}:
        raise ValueError("Only STM32F4 and explicit host consumers are maintained")
    policy = load_policy(sdk)
    if version is None:
        version = policy["semantic_version"]
    source = directory / (name + " source")
    build = directory / (name + " build")
    source.mkdir()
    # A parent Git identity must never become the SDK source identity.
    run_checked(["git", "init", "--quiet", str(source)])
    (source / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.31)\n'
        'project(installed_source_consumer LANGUAGES C CXX ASM)\n'
        'set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n'
        f'find_package(Nexus {version} EXACT CONFIG REQUIRED)\n'
        'nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")\n'
        'find_package(Nexus CONFIG REQUIRED)\n'
        'add_executable(parent_plain parent.c)\n'
        'nexus_add_firmware(installed_c SOURCES main.c LIBRARIES Nexus::AlgorithmsNumeric Nexus::Periodic)\n'
        'nexus_add_firmware(installed_cpp SOURCES main.cpp LIBRARIES '
        'Nexus::Log Nexus::BMP280 Nexus::Storage Nexus::MappedStorage Nexus::AMPIPC Nexus::I3CController Nexus::UserIoBroker Nexus::UserIoAsync Nexus::AlgorithmsNumeric Nexus::Periodic'
        + (' Nexus::STM32F407Handoff' if arm and chip == "stm32" else '') + ')\n'
        'target_compile_options(installed_cpp PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>")\n'
        'get_target_property(sdk_root Nexus::Config NEXUS_SOURCE_DIR)\n'
        'file(WRITE "${CMAKE_BINARY_DIR}/resolved-sdk.txt" "${sdk_root}")\n')
    (source / "parent.c").write_text(
        '#ifdef NEXUS_EFFECTIVE_CONFIG\n#error SDK leaked into unrelated parent target\n#endif\n'
        'int main(void) { return 0; }\n')
    code = ('#include "nexus_bindings.h"\n'
            '#include "nexus_factory_strong.h"\n'
            '#include "nexus_config.h"\n'
            '#ifndef NEXUS_PLATFORM_VERSION\n'
            '#error "Missing source interface version"\n'
            '#endif\n'
            f'#if NEXUS_FACTORY_ABI_EPOCH != {policy["factory_abi_epoch"]}U\n'
            '#error "Unsupported factory interface epoch"\n'
            '#endif\n'
            '#if __has_include("stm32f4xx.h") || __has_include("gd32f4xx.h")\n'
            '#error Vendor SDK leaked into product source\n#endif\n'
            '#if __has_include("private/stm32f407_provider.h") || __has_include("gd32f470_provider.h")\n'
            '#error Concrete provider leaked into product source\n#endif\n'
            '#include "nexus/algorithms/numeric.h"\n'
            '#include "nexus/components/periodic.h"\n'
            'int main(void) {\n'
            ' float bounded = 0.0F;\n'
            ' if (nx_clamp_f32(2.0F, -1.0F, 1.0F, &bounded) != NX_SUCCESS || bounded != 1.0F) return 11;\n'
            ' nx_periodic_t periodic;\n'
            ' nx_periodic_release_t released;\n'
            ' if (nx_periodic_reset(&periodic, 0U, 10U, NX_PERIODIC_SKIP) != NX_SUCCESS ||\n'
            '     nx_periodic_poll(&periodic, 20U, 1U, &released) != NX_SUCCESS ||\n'
            '     released.first_due != 20U || released.skipped != 1U) return 12;\n'
            '#if defined(NX_FACTORY_HAS_GPIO)\n'
            ' if (nx_factory_gpio_ref(NX_GPIO_REF_COUNT) != 0) return 7;\n'
            '#endif\n'
            ' nx_platform_start_result_t result = nx_platform_start();\n'
            ' if (result.primary != NX_SUCCESS) return 1;\n'
            ' return nx_platform_stop() == NX_SUCCESS ? 0 : 2;\n}\n')
    (source / "main.c").write_text(code)
    handoff = arm and chip == "stm32"
    (source / "main.cpp").write_text(
        '#include "nexus/components/log.h"\n'
        '#include "nexus/components/bmp280.h"\n'
        '#include "nexus/components/storage.h"\n'
        '#include "nexus/components/mapped_storage.h"\n'
        '#include "nexus/components/mapped_storage_owner.h"\n'
        '#include "nexus/components/amp_ipc_storage.h"\n'
        '#include "nexus/components/i3c_controller_storage.h"\n'
        '#include "nexus/components/user_io_async_storage.h"\n'
        + ('#include "nexus/soc/stm32f407_handoff.h"\n' if handoff else '')
        + '#include <cstring>\n' + code.replace(
            ' nx_platform_start_result_t result',
            ' nx_log_sink_port_t sink;\n std::memset(&sink, 0, sizeof(sink));\n'
            ' if (nx_log_init(nullptr, sink, NX_LOG_INFO) != NX_ERROR_INVALID) return 3;\n'
            ' if (nx_bmp280_compensate(nullptr, 0, 0, nullptr) != NX_ERROR_INVALID) return 4;\n'
            ' if (nx_mapped_storage_stop(nullptr) != NX_ERROR_INVALID) return 5;\n'
            ' if (nx_amp_ipc_construct(nullptr, nullptr) != NX_ERROR_INVALID) return 6;\n'
            ' if (nx_i3c_controller_construct(nullptr, nullptr) != NX_ERROR_INVALID) return 9;\n'
            ' if (nx_user_io_async_construct(nullptr, nullptr, 0U, nullptr) '
            '!= NX_ERROR_INVALID) return 10;\n'
            + (' if (nx_stm32f407_handoff_initialize(0) != NX_ERROR_INVALID) return 8;\n'
               if handoff else '') + ' nx_platform_start_result_t result'))
    arguments = ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
                 "-DCMAKE_BUILD_TYPE=Release", f"-DNexus_DIR={prefix / 'lib/cmake/Nexus'}",
                 "-DNEXUS_BUILD_TESTS=OFF", "-DNEXUS_BUILD_WORKLOAD=OFF"]
    if fixture:
        arguments.append("-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON")
    if contracts:
        arguments.append("-DNEXUS_BUILD_WORKLOAD=ON")
    if expected_revision:
        arguments.append("-DNEXUS_EXPECTED_SOURCE_REVISION=" + expected_revision)
    assembly = sdk / base_assembly(arm)
    if not arm:
        arguments.append("-DNEXUS_TEST_SUPPORT=ON")
    arguments.append(f"-DNEXUS_ASSEMBLY_FILE={assembly}")
    if arm:
        arguments.append(f"-DCMAKE_TOOLCHAIN_FILE={sdk / 'cmake/toolchains/arm-gcc.cmake'}")
    return source, build, arguments




def service_profile(specification):
    """Accept exactly one immutable entry from the reviewed transport plan."""
    if (not isinstance(specification, ServiceConsumer)
            or specification not in (*SERVICE_CONSUMERS, F103RB_CONSUMER)):
        raise ValueError("Service consumer differs from the canonical plan")
    return specification


def service_sources(sdk, specification):
    """Return only the exact reviewed scenario's authored consumer sources."""
    verification = service_directory(sdk, specification)
    if (specification == F103RB_CONSUMER or
            specification.scenario in {"foc_control", "motor_control"}):
        return {"main.c": verification / "main.c"}
    if specification.scenario.startswith("f4_"):
        authored = tomllib.loads((verification / specification.assembly).read_text())
        board = PurePosixPath(authored["board_package"])
        if (board.is_absolute() or len(board.parts) != 1 or
                board.parts[0] in {"", ".", ".."} or
                board.as_posix() != authored["board_package"] or
                "\\" in authored["board_package"]):
            raise ValueError("F4 reference requires its canonical Board directory")
        name = (board / "board.json").as_posix()
        if specification.scenario == "f4_family":
            consumer = Path(sdk) / "tests/integration/assemblies/crc_assembly/consumer.c"
        elif specification.scenario == "f4_gpio":
            consumer = verification / "gpio_consumer.c"
        elif (specification.scenario == "f4_graphics_sdram" or
              (specification.scenario == "f4_graphics" and
               specification.assembly != "image-only.toml")):
            graphics = Path(sdk) / "tests/integration/assemblies/stm32f4_graphics"
            return {"main.c": graphics / "sustained_consumer.c",
                    "sustained_sequence.c": graphics / "sustained_sequence.c",
                    "sustained_sequence.h": graphics / "sustained_sequence.h",
                    name: verification / name}
        elif specification.scenario == "f4_capture_audio":
            consumer = verification / "frame_session.c"
        elif specification.scenario == "f4_qspi_mapped":
            consumer = verification / "mapped_consumer.c"
        elif specification.scenario in {"f4_pwm_adc", "f4_pwm_adc_loop",
                                        "f4_freertos_stop", "f4_power_stage"}:
            consumer = verification / "main.c"
        else:
            consumer = verification / "consumer.c"
        return {"main.c": consumer,
                name: verification / name}
    if specification.scenario == "secure_services":
        selected = verification / Path(specification.assembly).parent
        return {"application.c": selected / "application.c",
                "application.h": selected / "application.h",
                "composition.c": selected / "composition.c",
                "public_ca.h": verification / "public_ca.h"}
    if specification.scenario in {"common_components", "smart_components"}:
        return {name: verification / name for name in
                ("application.c", "application.h", "composition.c")}
    if specification.scenario == "image_window":
        return {"main.c": verification / "main.c",
                "layout.json": verification / "layout.json"}
    if specification.scenario == "smbus":
        return {"main.c": verification / "services.c",
                "board/board.json": verification / "board/board.json"}
    if specification.scenario in {"loaned_rx", "mcuboot_control"}:
        composition = ("composition.c" if specification.scenario == "loaned_rx"
                       else Path(specification.assembly).stem + ".c")
        return {"application.c": verification / "application.c",
                "application.h": verification / "application.h",
                "composition.c": verification / composition}
    if specification.scenario == "mcuboot_boot":
        return {name: verification / name for name in
                ("main.c", "layout.json", "public_key.c")}
    if specification.scenario == "mcuboot_swap":
        return {"main.c": verification / "main.c",
                "layout.json": verification / "layout.json",
                "public_key.c": verification.parent / "mcuboot_boot/public_key.c"}
    return {"main.c": verification / "services.c"}








def prepare_service_consumer(prefix, directory, specification, run_checked, *,
                             expected_revision, fixture=False):
    """Copy an installed public scenario; external packages stay consumer-owned."""
    specification = service_profile(specification)
    sdk = Path(prefix) / "share/nexus/src"
    verification = service_directory(sdk, specification)
    assembly = regular_file(verification / specification.assembly)
    canonical_sources = service_sources(sdk, specification)
    for path in canonical_sources.values():
        regular_file(path)
    model_controls = specification.name == "native mcuboot control"
    if model_controls:
        native_model_composition(sdk, (assembly, *canonical_sources.values()))
    source = directory / (specification.name + " source")
    build = directory / (specification.name + " build")
    source.mkdir()
    run_checked(["git", "init", "--quiet", str(source)])
    shutil.copyfile(assembly, source / "assembly.toml")
    for name, path in canonical_sources.items():
        target = source / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, target)
    secure = specification.scenario == "secure_services"
    boot = specification.scenario in {"mcuboot_boot", "mcuboot_swap"}
    (source / "private_headers.c").write_text(
        '#if __has_include("stm32f4xx.h") || '
        '__has_include("stm32f1xx.h") || '
        '__has_include("gd32f4xx.h") || __has_include("provider.h")\n'
        '#error Private hardware state leaked into the public consumer\n'
        '#endif\n'
        + ('#if __has_include("mbedtls/ssl.h") || '
           '__has_include("core_mqtt.h") || __has_include("lwip/init.h")\n'
           '#error Supplier headers leaked into public secure APIs\n#endif\n'
           if secure else '')
        + ('#if __has_include("lwip/init.h") || '
           'defined(NEXUS_LWIP_LOANED_RX)\n'
           '#error Selected lwIP layout leaked into generic API\n#endif\n'
           if specification.scenario == "loaned_rx" else '')
        + ('#if __has_include("flash_map_backend/flash_map_backend.h") || '
           '__has_include("bootutil/bootutil.h") || '
           '__has_include("mcuboot_config/mcuboot_config.h")\n'
           '#error MCUboot composition leaked into generic API\n#endif\n'
           if specification.scenario.startswith("mcuboot_") else '')
        + '_Static_assert(1, "Public service include isolation");\n')
    libraries = {
        "common_services": "Nexus::Settings Nexus::OSWait Nexus::LwIPStorage",
        "common_components": "",
        "smart_components": "",
        "device_tmp117": "Nexus::TMP117I2C",
        "smbus": "Nexus::SMBus",
        "image_window": "",
        "f1_family": "",
        "f4_family": "",
        "f4_gpio": "",
        "f4_crypto": "",
        "f4_sdram": "",
        "f4_qspi": "",
        "f4_qspi_mapped": "Nexus::MappedStorage",
        "f4_sdio_hs": "",
        "f4_power": "",
        "f4_capture_audio": "",
        "f4_graphics": "",
        "f4_graphics_sdram": "",
        "f4_sai": "",
        "f4_pwm_adc": "",
        "f4_pwm_adc_loop": "",
        "f4_power_stage": "",
        "f4_freertos_stop": "",
        "foc_control": ("Nexus::AxisControl Nexus::DriveControl "
                        "Nexus::CurrentControl Nexus::ModulationPhase"),
        "motor_control": "",
    }
    selected_setup = ""
    if specification.scenario == "common_components":
        selected_setup = (
            'add_library(installed_public STATIC application.c private_headers.c)\n'
            'target_link_libraries(installed_public PRIVATE Nexus::Algorithms '
            'Nexus::AlgorithmsCMSISDSP Nexus::Periodic Nexus::FlashDB '
            'Nexus::LittleFS Nexus::FatFS Nexus::SFUD Nexus::RTT Nexus::Shell)\n'
            'nexus_apply_target_policy(installed_public)\n'
            'nexus_target_warnings(installed_public STRICT)\n'
            'nexus_add_firmware(installed_services SOURCES composition.c\n'
            '  LIBRARIES installed_public Nexus::ShellStorage'
            + (' Nexus::CmBacktrace' if specification.arm else '') + ')\n'
            + ('target_compile_definitions(installed_services PRIVATE NX_COMPONENTS_F407=1)\n'
               if specification.arm else ''))
    elif specification.scenario == "smart_components":
        selected_setup = (
            'add_library(installed_public STATIC application.c private_headers.c)\n'
            'target_link_libraries(installed_public PRIVATE '
            'Nexus::ATECC608B Nexus::LSM6DSOX Nexus::CANopen)\n'
            'nexus_apply_target_policy(installed_public)\n'
            'nexus_target_warnings(installed_public STRICT)\n'
            'nexus_add_firmware(installed_services SOURCES composition.c\n'
            '  LIBRARIES installed_public)\n')
    elif specification.scenario == "f4_freertos_stop":
        selected_setup = (
            'nexus_add_stm32f4_freertos_stop(selected_stop)\n'
            'nexus_add_firmware(installed_services SOURCES main.c private_headers.c\n'
            '  LIBRARIES selected_stop)\n')
    elif specification.scenario in {"loaned_rx", "mcuboot_control"}:
        generic, storage = (("Nexus::LwIPLoanedRX", "Nexus::LwIPLoanedRXStorage")
                            if specification.scenario == "loaned_rx" else
                            ("Nexus::MCUBootControl", "Nexus::MCUBootPort"))
        visibility = ("PUBLIC" if specification.scenario == "mcuboot_control"
                      else "PRIVATE")
        selected_setup = (('nexus_add_mcuboot_control()\n'
                           if specification.scenario == "mcuboot_control" else '')
            + 'add_library(installed_public STATIC application.c private_headers.c)\n'
            + f'target_link_libraries(installed_public {visibility} {generic})\n'
            + 'nexus_apply_target_policy(installed_public)\n'
            + 'nexus_target_warnings(installed_public STRICT)\n'
            + 'nexus_add_firmware(installed_services SOURCES composition.c\n'
            + f'  LIBRARIES installed_public {storage}'
            + (' Nexus::NativeModel' if model_controls else '') + ')\n')
    elif specification.scenario == "f4_power":
        selected_setup = (
            'nexus_add_stm32f4_sleep(selected_power)\n'
            'nexus_add_firmware(installed_services SOURCES main.c private_headers.c\n'
            '  LIBRARIES selected_power)\n')
    elif specification.scenario == "mcuboot_swap":
        selected_setup = (
            'nexus_add_mcuboot_swap_boot()\n'
            'add_library(installed_public STATIC private_headers.c)\n'
            'target_link_libraries(installed_public PRIVATE Nexus::MCUBootSwapControl)\n'
            'nexus_apply_target_policy(installed_public)\n'
            'nexus_target_warnings(installed_public STRICT)\n'
            'get_target_property(mcuboot_source Nexus::MCUBootSwapControl NEXUS_MCUBOOT_SOURCE)\n'
            'file(READ "${CMAKE_CURRENT_SOURCE_DIR}/layout.json" reference_layout)\n'
            'file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/reference")\n'
            'set(regions "/* Authored scratch software reference. */\\n")\n'
            'foreach(role PRIMARY SECONDARY SCRATCH)\n'
            '  if(role STREQUAL "PRIMARY")\n'
            '    set(index 1)\n'
            '  elseif(role STREQUAL "SECONDARY")\n'
            '    set(index 2)\n'
            '  else()\n'
            '    set(index 3)\n'
            '  endif()\n'
            '  string(JSON origin GET "${reference_layout}" regions ${index} origin)\n'
            '  string(JSON size GET "${reference_layout}" regions ${index} size)\n'
            '  string(APPEND regions "#define REFERENCE_${role}_ORIGIN ${origin}U\\n"\n'
            '    "#define REFERENCE_${role}_SIZE ${size}U\\n")\n'
            'endforeach()\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/reference/reference_regions.h" "${regions}")\n'
            'nexus_add_firmware(installed_services SOURCES main.c public_key.c\n'
            '  LIBRARIES installed_public Nexus::MCUBootSwapBootStorage Nexus::MCUBootSwapPort)\n'
            'target_include_directories(installed_services PRIVATE "${CMAKE_BINARY_DIR}/reference")\n'
            'target_include_directories(installed_services SYSTEM PRIVATE "${mcuboot_source}/boot/bootutil/include")\n')
    elif boot:
        selected_setup = (
            'nexus_add_mcuboot_boot()\n'
            'add_library(installed_public STATIC private_headers.c)\n'
            'target_link_libraries(installed_public PRIVATE Nexus::MCUBootControl)\n'
            'nexus_apply_target_policy(installed_public)\n'
            'nexus_target_warnings(installed_public STRICT)\n'
            'file(READ "${CMAKE_CURRENT_SOURCE_DIR}/layout.json" reference_layout)\n'
            'foreach(role PRIMARY SECONDARY)\n'
            '  if(role STREQUAL "PRIMARY")\n'
            '    set(index 1)\n'
            '  else()\n'
            '    set(index 2)\n'
            '  endif()\n'
            '  string(JSON REFERENCE_${role}_ORIGIN GET "${reference_layout}" regions ${index} origin)\n'
            '  string(JSON REFERENCE_${role}_SIZE GET "${reference_layout}" regions ${index} size)\n'
            'endforeach()\n'
            'file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/reference")\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/reference/reference_regions.h"\n'
            '  "#define REFERENCE_PRIMARY_ORIGIN ${REFERENCE_PRIMARY_ORIGIN}U\\n"\n'
            '  "#define REFERENCE_PRIMARY_SIZE ${REFERENCE_PRIMARY_SIZE}U\\n"\n'
            '  "#define REFERENCE_SECONDARY_ORIGIN ${REFERENCE_SECONDARY_ORIGIN}U\\n"\n'
            '  "#define REFERENCE_SECONDARY_SIZE ${REFERENCE_SECONDARY_SIZE}U\\n")\n'
            'nexus_add_firmware(installed_services SOURCES main.c public_key.c\n'
            '  LIBRARIES installed_public Nexus::MCUBootBootStorage)\n'
            'target_include_directories(installed_services PRIVATE "${CMAKE_BINARY_DIR}/reference")\n')
    version = load_policy(sdk)["semantic_version"]
    (source / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.31)\n'
        'project(installed_service_consumer LANGUAGES C ASM)\n'
        'set(CMAKE_C_STANDARD 11)\n'
        'set(CMAKE_C_STANDARD_REQUIRED ON)\n'
        'set(CMAKE_C_EXTENSIONS OFF)\n'
        'set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n'
        f'find_package(Nexus {version} EXACT CONFIG REQUIRED)\n'
        'nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")\n'
        + ('nexus_add_lwip()\n' if secure or specification.scenario in {
            'common_services', 'loaned_rx'} else '')
        + ('nexus_add_tls()\n'
           'nexus_add_coremqtt()\n'
           'add_library(installed_public STATIC application.c private_headers.c)\n'
           'target_link_libraries(installed_public PRIVATE Nexus::TLS Nexus::CoreMQTT)\n'
           'nexus_apply_target_policy(installed_public)\n'
           'nexus_target_warnings(installed_public STRICT)\n'
           + 'nexus_add_firmware(installed_services SOURCES composition.c\n'
           '  LIBRARIES installed_public Nexus::TLSStorage Nexus::CoreMQTTStorage\n'
           '  Nexus::LwIPStorage)\n' if secure else selected_setup if selected_setup else
           'nexus_add_firmware(installed_services SOURCES main.c private_headers.c'
           + (' sustained_sequence.c' if "sustained_sequence.c" in canonical_sources else '')
           + '\n'
           + ('  LIBRARIES ' + libraries[specification.scenario]
              if libraries[specification.scenario] else '') + ')\n')
        + ('target_compile_definitions(installed_services PRIVATE '
           'NX_GRAPHICS_SDRAM_REFERENCE=1)\n'
           if specification.scenario == "f4_graphics_sdram" else '')
        + 'nexus_target_warnings(installed_services STRICT)\n'
        'get_target_property(sdk_root Nexus::Config NEXUS_SOURCE_DIR)\n'
        'get_target_property(config_root Nexus::Platform NEXUS_CONFIG_DIR)\n'
        'file(WRITE "${CMAKE_BINARY_DIR}/resolved-sdk.txt" "${sdk_root}")\n'
        'file(WRITE "${CMAKE_BINARY_DIR}/resolved-config.txt" "${config_root}")\n')
    command = ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
               "-DCMAKE_BUILD_TYPE=Release",
               f"-DNexus_DIR={Path(prefix) / 'lib/cmake/Nexus'}",
               "-DNEXUS_BUILD_TESTS=OFF", "-DNEXUS_BUILD_WORKLOAD=OFF",
               f"-DNEXUS_ASSEMBLY_FILE={source / 'assembly.toml'}",
               "-DNEXUS_EXPECTED_SOURCE_REVISION=" + expected_revision]
    if fixture:
        command.append("-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON")
    if specification.arm:
        command.append("-DCMAKE_TOOLCHAIN_FILE=" +
                       str(sdk / "cmake/toolchains/arm-gcc.cmake"))
    else:
        command.append("-DNEXUS_TEST_SUPPORT=ON")
    return source, build, command


def prepare_selected_consumer(prefix, directory, name, assembly_name, smoke_name,
                              run_checked, *, expected_revision):
    """Reuse installed canonical inputs through a separate public C project."""
    sdk = prefix / "share/nexus/src"
    verification = sdk / "cmake/package/verification/io_evolution"
    relative = PurePosixPath(assembly_name)
    if (relative.is_absolute() or ".." in relative.parts or
            "\\" in assembly_name or str(relative) != assembly_name or
            relative.suffix != ".toml"):
        raise ValueError("Selected consumer requires a canonical SDK-relative TOML")
    assembly = regular_file(sdk / assembly_name)
    if not re.fullmatch(r"[a-z0-9-]+", smoke_name):
        raise ValueError("Selected consumer smoke name is invalid")
    smoke = regular_file(verification / "consumers" / (smoke_name + ".c"))
    authored = tomllib.loads(assembly.read_text())
    if type(authored.get("schema")) is not int or authored["schema"] != 2:
        raise ValueError("Selected consumer requires assembly schema 2")
    model_controls = smoke_name in NATIVE_TIME_SMOKES
    if model_controls:
        selected_domain((name, assembly_name, smoke_name))
        native_model_composition(sdk, (assembly, smoke))
    source = directory / ("selected " + name + " source")
    build = directory / ("selected " + name + " build")
    source.mkdir()
    run_checked(["git", "init", "--quiet", str(source)])
    version = load_policy(sdk)["semantic_version"]
    (source / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.31)\n'
        'project(installed_selected_consumer LANGUAGES C ASM)\n'
        'set(CMAKE_C_STANDARD 11)\n'
        'set(CMAKE_C_STANDARD_REQUIRED ON)\n'
        'set(CMAKE_C_EXTENSIONS OFF)\n'
        'set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n'
        f'find_package(Nexus {version} EXACT CONFIG REQUIRED)\n'
        'nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")\n'
        'nexus_add_firmware(installed_selected SOURCES main.c private_headers.c'
        + (' LIBRARIES Nexus::NativeModel' if model_controls else '') + ')\n'
        'get_target_property(sdk_root Nexus::Config NEXUS_SOURCE_DIR)\n'
        'get_target_property(config_root Nexus::Platform NEXUS_CONFIG_DIR)\n'
        'file(WRITE "${CMAKE_BINARY_DIR}/resolved-sdk.txt" "${sdk_root}")\n'
        'file(WRITE "${CMAKE_BINARY_DIR}/resolved-config.txt" "${config_root}")\n')
    shutil.copyfile(smoke, source / "main.c")
    (source / "private_headers.c").write_text(
        '#if __has_include("stm32f4xx.h")\n'
        '#error Vendor SDK leaked into product source\n#endif\n'
        '#if __has_include("private/stm32f407_provider.h") || '
        '__has_include("drivers/ethernet/stm32f407_eth_frames.h") || '
        '__has_include("drivers/audio/stm32f407_audio.h") || '
        '__has_include("drivers/capture/stm32f407_capture.h") || '
        '__has_include("can_controller.h") || '
        '__has_include("usb_device_controller.h")\n'
        '#error Private provider leaked into product source\n#endif\n'
        '_Static_assert(1, "Public source include isolation");\n')
    command = ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
               "-DCMAKE_BUILD_TYPE=Release",
               f"-DNexus_DIR={prefix / 'lib/cmake/Nexus'}",
               "-DNEXUS_BUILD_TESTS=OFF", "-DNEXUS_BUILD_WORKLOAD=OFF",
               f"-DNEXUS_ASSEMBLY_FILE={assembly}",
               "-DNEXUS_EXPECTED_SOURCE_REVISION=" + expected_revision]
    if authored["backend"] != "native":
        command.append(f"-DCMAKE_TOOLCHAIN_FILE={sdk / 'cmake/toolchains/arm-gcc.cmake'}")
    else:
        command.append("-DNEXUS_TEST_SUPPORT=ON")
    return source, build, command


def check_native_time_image(sdk, source, build, config, commands, run_checked):
    """Observe this Linux host fixture, not MCU RAM or a general ELF loader.

    Canonical C executes real table methods and checks the entire face/ops
    spans against live /proc/self/maps. nm records only selected retained
    software objects. Neither symbol type nor ELF section flags prove runtime
    read-only mappings, and this observation never claims total RAM or HIL.
    """
    resolved = json.loads((config / "resolved.json").read_text())
    if (resolved.get("soc_family") != "native" or
            resolved.get("backend") != "native" or
            resolved.get("cpu", {}).get("arch") != "native"):
        raise ValueError("Native observation requires the actual Native domain")
    verification = sdk / "cmake/package/verification/io_evolution"
    main = file_identity(source / "main.c")
    matches = []
    for profile in ("pair", "empty"):
        canonical = verification / "consumers" / ("native-time-" + profile + ".c")
        if canonical.is_file() and file_identity(canonical)["sha256"] == main["sha256"]:
            matches.append(profile)
    if len(matches) != 1:
        raise ValueError("Native consumer differs from the installed canonical C scenario")
    profile = matches[0]
    assembly = verification / ("native-time-" + profile + ".toml")
    composition_includes = native_model_composition(
        sdk, (assembly, verification / "consumers" / ("native-time-" + profile + ".c")))
    authored = tomllib.loads(assembly.read_text())
    expected = {(kind, name): item for kind in ("rtc", "lptim")
                for name, item in authored.get(kind, {}).items()}
    actual = resolved.get("controllers", [])
    if (not isinstance(actual, list) or len(actual) != len(expected) or
            {(item.get("kind"), item.get("id")) for item in actual} != set(expected)):
        raise ValueError("Native selected controller identities differ from the canonical assembly")
    for item in actual:
        want = expected[(item["kind"], item["id"])]
        if item.get("mode") != want["mode"] or (
                item["kind"] == "lptim" and item.get("tick_hz") != want["tick_hz"]):
            raise ValueError("Native selected mode/rate differs from the canonical assembly")
    for entry in commands:
        file = Path(entry["file"]).resolve()
        if file not in {source / "main.c", source / "private_headers.c", config / "bindings.c"}:
            continue
        argv = entry.get("arguments") or shlex.split(entry["command"])
        if argv.count("-c") != 1:
            raise ValueError("Native compile row does not identify one actual source")
        selected = Path(argv[argv.index("-c") + 1])
        if not selected.is_absolute():
            selected = Path(entry["directory"]) / selected
        if selected.resolve() != file:
            raise ValueError("Native compile row source and -c argument disagree")
        if file.parent == source and private_compile_inputs(
                entry, sdk, composition_includes=composition_includes):
            raise ValueError("Private Native state leaked into the public consumer")
    if sum(Path(entry["file"]).resolve() == config / "bindings.c" for entry in commands) != 1:
        raise ValueError("Native generated bindings have no unique compile row")
    image = build / "bin/installed_selected"
    with image.open("rb") as stream:
        header = stream.read(20)
    if len(header) != 20 or header[:6] != b"\x7fELF\x02\x01" or header[18:20] != b"\x3e\x00":
        raise ValueError("Native observation supports only actual little-endian x86_64 ELF64")
    inputs = {
        "elf": image, "resolved": config / "resolved.json",
        "bindings": config / "bindings.c", "compile_commands": build / "compile_commands.json",
        "canonical_source": verification / "consumers" / ("native-time-" + profile + ".c"),
        "assembly": assembly, "sdk_manifest": sdk / ".nexus-source-sdk.json",
        "public_source": source / "main.c", "private_probe": source / "private_headers.c",
    }
    before = {name: file_identity(path) for name, path in inputs.items()}
    runtime = run_checked([str(image)])
    if runtime.returncode:
        raise ValueError("Native canonical runtime failed")
    observed = run_checked(["nm", "-S", "--defined-only", "--format=posix", str(image)])
    if observed.returncode or len(observed.stdout) > 4 * 1024 * 1024:
        raise ValueError("Native symbol observation failed or exceeded its bound")
    symbols = {}
    for line in observed.stdout.splitlines():
        fields = line.split()
        if not fields:
            continue
        name = fields[0]
        if not (name.startswith("s_nx_port_") or name in {
                "nx_native_rtc_ops", "nx_native_lptim_ops",
                "nx_native_time_clock_read", "s_nx_native_time_clock"}):
            continue
        if (len(fields) != 4 or name in symbols or
                not re.fullmatch(r"[0-9a-fA-F]+", fields[2]) or
                not re.fullmatch(r"[0-9a-fA-F]+", fields[3])):
            raise ValueError("Native selected symbol identity is ambiguous")
        symbols[name] = {"type": fields[1], "address": int(fields[2], 16),
                         "size": int(fields[3], 16)}
    states = {"s_nx_port_" + name.replace("-", "_") for _, name in expected}
    required = set(states)
    if expected:
        required.update(("nx_native_rtc_ops", "nx_native_lptim_ops",
                         "nx_native_time_clock_read", "s_nx_native_time_clock"))
    if set(symbols) != required or any(item["size"] <= 0 for item in symbols.values()):
        raise ValueError("Native selected provider retention differs from the resolved selection")
    if before != {name: file_identity(path) for name, path in inputs.items()}:
        raise ValueError("Native observation inputs changed during execution")
    return {"kind": "native-time-host-observation", "status": "passed",
            "physical_status": "not_executed", **before,
            "selected_state_count": len(states),
            "selected_state_bytes": sum(symbols[name]["size"] for name in states),
            "symbols": symbols,
            "qualification": "This Linux x86_64 canonical runtime and selected symbol subset only; not total RAM, MCU or hardware qualification."}


def check_selected_image(sdk, source, build, run_checked, *,
                         specification=None):
    """Bind selected artifacts to actual resources and the retained provider."""
    if (build / "resolved-sdk.txt").read_text() != str(sdk):
        raise ValueError("Selected consumer resolved another source SDK")
    composition_includes = ()
    if specification is not None and selected_domain(specification) == "native-time":
        _, assembly, smoke = specification
        canonical = sdk / "cmake/package/verification/io_evolution/consumers" / (smoke + ".c")
        if (source / "main.c").read_bytes() != regular_file(canonical).read_bytes():
            raise ValueError("Native consumer differs from the installed canonical C scenario")
        composition_includes = native_model_composition(
            sdk, (sdk / assembly, canonical))
    commands = json.loads((build / "compile_commands.json").read_text())
    products = [entry for entry in commands
                if Path(entry["file"]).resolve() in
                {source / "main.c", source / "private_headers.c"}]
    if (len(products) != 2 or
            {Path(entry["file"]).name for entry in products} !=
            {"main.c", "private_headers.c"} or
            any(private_compile_inputs(entry, sdk,
                    composition_includes=composition_includes)
                for entry in products)):
        raise ValueError("Selected consumer private inputs leaked into product")
    config = Path((build / "resolved-config.txt").read_text())
    resolved = json.loads((config / "resolved.json").read_text())
    if specification is not None:
        domain = selected_domain(specification)
        if ((domain == "native-time") !=
                (resolved.get("cpu", {}).get("arch") == "native")):
            raise ValueError("Selected consumer differs from its reviewed domain")
    if resolved.get("backend") == "native":
        return check_native_time_image(sdk, source, build, config, commands, run_checked)
    artifacts = {suffix: file_identity(build / "bin" /
                                      ("installed_selected." + suffix))
                 for suffix in ("elf", "bin", "map")}
    if any(record["size"] == 0 for record in artifacts.values()):
        raise ValueError("Selected consumer artifact is empty")
    config = Path((build / "resolved-config.txt").read_text())
    resources_path = build / "bin/installed_selected.resources.json"
    resources = json.loads(resources_path.read_text())
    if (resources["status"] != "passed" or
            resources["elf"] != artifacts["elf"] or
            resources["resolved"] != file_identity(config / "resolved.json")):
        raise ValueError("Selected consumer resource/configuration binding failed")
    retention_path = build / "provider-retention.json"
    command = [sys.executable, "-B",
                 str(sdk / "tools/measurement/retention.py"),
                 "--elf", artifacts["elf"]["path"],
                 "--bindings", str(config / "bindings.c"),
                 "--resolved", str(config / "resolved.json"),
                 "--output", str(retention_path)]
    run_checked(command)
    retention = json.loads(retention_path.read_text())
    if (retention["status"] != "passed" or
            retention["elf"] != artifacts["elf"]):
        raise ValueError("Selected consumer provider retention failed")
    return {"artifacts": artifacts, "resources": file_identity(resources_path),
            "resolved": file_identity(config / "resolved.json"),
            "retention": file_identity(retention_path)}


SERVICE_SYMBOLS = frozenset({
    "nx_settings_open", "nx_settings_get", "nx_settings_set",
    "nx_settings_commit", "nx_settings_close", "nx_wait_select",
    "nx_lwip_adapter_start", "nx_lwip_adapter_apply_link",
    "nx_lwip_adapter_service", "nx_lwip_adapter_stop", "lwip_init",
    "tcp_new", "udp_new", "nx_platform_start", "nx_platform_stop",
    "nx_factory_gpio",
})


def secure_service_symbols(specification):
    """Share the authoritative component-retention symbol contract."""
    from tools.measurement.retention import secure_service_symbols as required
    service_profile(specification)
    return required(specification.arm)


def service_symbols(specification):
    """Required linked methods come from the exact immutable scenario entry."""
    service_profile(specification)
    if specification.scenario == "f4_power_stage":
        symbols = {"nx_platform_start", "nx_platform_stop",
                   "nx_factory_power_stage", "nx_power_stage_state",
                   "nx_stm32_power_stage_prepare",
                   "nx_stm32_power_stage_domain_prepare"}
        if specification.assembly == "pair.toml":
            symbols.add("nx_stm32_adc_pair_prepare")
        elif specification.assembly == "dc.toml":
            symbols.update({"nx_stm32_power_stage_dc_prepare",
                            "nx_stm32_single_shunt_prepare"})
        return frozenset(symbols)
    if specification.scenario == "foc_control":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_axis_initialize", "nx_axis_step",
                          "nx_drive_initialize", "nx_drive_step",
                          "nx_drive_reference_publish", "nx_drive_inhibit",
                          "nx_drive_track_voltage", "nx_current_convert",
                          "nx_modulation_phase_plan", "nx_motor_voltage_step"})
    if specification.scenario == "motor_control":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_motor_initialize", "nx_motor_step",
                          "nx_axis_initialize", "nx_axis_accept", "nx_axis_step"})
    if specification.scenario == "smart_components":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_atecc608b_init", "nx_lsm6dsox_init",
                          "nx_canopen_init"})
    if specification.scenario == "f4_freertos_stop":
        return frozenset({"nx_freertos_suppress_ticks_and_sleep",
                          "nx_stm32_freertos_stop_arm",
                          "nx_clock_domain_construct", "nx_clock_domain_close"})
    if specification.scenario in {"f4_pwm_adc", "f4_pwm_adc_loop"}:
        prefix = ("nx_stm32_pwm_adc_loop" if
                  specification.scenario == "f4_pwm_adc_loop" else
                  "nx_stm32_pwm_adc")
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          prefix + "_prepare", prefix + "_close"})
    if specification.scenario == "secure_services":
        return secure_service_symbols(specification)
    if specification.scenario == "common_components":
        symbols = {"nx_platform_start", "nx_platform_stop", "nx_clamp_f32",
                   "nx_periodic_reset", "nx_periodic_poll", "nx_cmsis_dot_f32",
                   "arm_dot_prod_f32", "nx_flashdb_open", "fdb_kvdb_init",
                   "fdb_tsdb_init", "nx_littlefs_mount", "lfs_mount",
                   "nx_fatfs_mount", "f_mount", "nx_sfud_init", "sfud_write",
                   "nx_rtt_init", "SEGGER_RTT_Init", "nx_shell_init", "shellInit"}
        if specification.arm:
            symbols.update({"nx_cm_backtrace_init", "cm_backtrace_init",
                            "nx_cm_backtrace_record", "cm_backtrace_call_stack_any"})
        return frozenset(symbols)
    if specification.scenario == "smbus":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_smbus_binding", "nx_factory_i2c_device",
                          "nx_factory_i2c", "nx_smbus_initialize",
                          "nx_smbus_prepare", "nx_smbus_submit",
                          "nx_smbus_service", "nx_smbus_stop"})
    if specification.scenario == "device_tmp117":
        return frozenset({"nx_tmp117_init", "nx_tmp117_begin", "nx_tmp117_poll",
                          "nx_tmp117_cancel", "nx_tmp117_stop",
                          "nx_tmp117_i2c_transport", "nx_platform_start",
                          "nx_platform_stop", "nx_factory_gpio"})
    if specification.scenario == "image_window":
        return frozenset({"nx_platform_start", "nx_platform_stop", "image_data"})
    if specification.scenario == "loaned_rx":
        return frozenset({"nx_platform_start", "nx_platform_stop", "lwip_init",
                          "nx_factory_gpio", "nx_gpio_port_read",
                          "nx_lwip_loaned_adapter_start",
                          "nx_lwip_adapter_service", "nx_lwip_adapter_stop"})
    if specification.scenario == "mcuboot_control":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_mcuboot_query", "nx_mcuboot_request",
                          "boot_swap_type_multi", "boot_set_pending_multi",
                          "flash_area_read", "flash_area_write"})
    if specification.scenario in {"mcuboot_boot", "mcuboot_swap"}:
        return frozenset({"nx_platform_start", "nx_platform_stop", "boot_go",
                          "bootutil_img_validate", "bootutil_verify_sig",
                          "flash_area_read", "flash_area_write",
                          "flash_area_erase", "nx_factory_flash", "bootutil_keys",
                          "bootutil_key_cnt"})
    if specification.scenario == "f4_gpio":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_gpio_signal", "nx_gpio_signal_write",
                          "nx_stm32_gpio_ops"})
    if specification == F103RB_CONSUMER:
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_gpio_signal", "nx_gpio_signal_write",
                          "nx_factory_uart", "nx_uart_port_submit",
                          "nx_stm32f1_gpio_ops", "nx_stm32f1_uart_ops"})
    if specification.scenario == "f4_family":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_chip_info_read", "nx_factory_crc",
                          "nx_crc_port_compute", "nx_stm32_crc_ops"})
    if specification.scenario == "f4_power":
        return frozenset({"nx_platform_start", "nx_platform_suspend",
                          "nx_platform_resume", "nx_platform_stop", "nx_factory_rtc",
                          "nx_clock_domain_construct", "nx_clock_domain_close",
                          "nx_clock_domain_reopen", "nx_stm32_standby_enter",
                          "nx_stm32_power_wake_status", "nx_stm32_rtc_ops",
                          "nx_rtc_port_wakeup", "nx_rtc_port_wake_route",
                          "nx_rtc_port_standby_prepare"})
    if specification.scenario == "f4_crypto":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_cipher", "nx_factory_hash",
                          "nx_cipher_port_query", "nx_hash_port_query",
                          "nx_stm32f4_cipher_ops", "nx_stm32f4_hash_ops"})
    if specification.scenario == "f4_sdram":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_external_bus", "nx_factory_memory_window",
                          "nx_external_bus_port_state", "nx_memory_window_port_acquire",
                          "nx_memory_window_port_release", "nx_memory_window_port_geometry"})
    if specification.scenario == "f4_qspi_mapped":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_external_bus", "nx_external_bus_port_state",
                          "nx_factory_mapped_storage", "nx_mapped_storage_geometry",
                          "nx_mapped_storage_acquire", "nx_mapped_storage_release",
                          "nx_mapped_storage_stop",
                          "nx_stm32_qspi_mapped_ops", "HAL_QSPI_MemoryMapped"})
    if specification.scenario == "f4_sdio_hs":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_block", "nx_block_port_activate",
                          "nx_factory_block_async", "nx_block_read_prepare",
                          "nx_block_async_submit", "nx_block_async_cancel",
                          "nx_block_async_service", "nx_request_result",
                          "nx_block_port_sync", "nx_block_port_stop",
                          "nx_stm32_sdio_prepare",
                          "nx_stm32_sdio_ops"})
    if specification.scenario == "f4_qspi":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_external_bus", "nx_factory_flash_async",
                          "nx_factory_flash_async_flash",
                          "nx_external_bus_port_state", "nx_external_bus_port_stop",
                          "nx_flash_geometry_sector_count",
                          "nx_flash_port_geometry", "nx_flash_port_read",
                          "nx_flash_port_recover", "nx_flash_async_prepare",
                          "nx_flash_async_submit", "nx_flash_async_cancel",
                          "nx_flash_async_service", "nx_flash_async_stop",
                          "nx_stm32_qspi_bus_ops", "nx_stm32_qspi_async_ops",
                          "nx_stm32_qspi_flash_ops", "HAL_QSPI_Init"})
    if specification.scenario == "f4_capture_audio":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_capture", "nx_capture_port_start_frames",
                          "nx_capture_port_service", "nx_capture_port_stop",
                          "nx_stream_initialize", "nx_frame_layout_planar",
                          "nx_frame_stream_initialize", "nx_stream_acquire",
                          "nx_stream_release", "nx_stm32_capture_frames_ops"})
    if specification.scenario in {"f4_graphics", "f4_graphics_sdram"}:
        symbols = {"nx_platform_start", "nx_platform_stop", "nx_factory_image",
                   "nx_image_port_query", "nx_stm32_image_ops"}
        if specification.assembly != "image-only.toml":
            symbols.update({"nx_factory_display", "nx_display_port_query",
                            "nx_display_port_snapshot", "nx_stm32_ltdc_ops",
                            "nx_graphics_reference_initialize",
                            "nx_graphics_reference_step", "nx_graphics_reference_stop"})
            symbols.update({
                "nx_image_prepare", "nx_image_port_submit", "nx_image_port_service",
                "nx_display_prepare", "nx_display_port_submit",
                "nx_display_port_service", "nx_display_port_stop",
            })
        if specification.scenario == "f4_graphics_sdram":
            symbols.update({
                "nx_image_prepare", "nx_image_port_submit", "nx_image_port_service",
                "nx_display_prepare", "nx_display_port_submit",
                "nx_display_port_service", "nx_display_port_stop",
                "nx_request_initialize", "nx_request_state", "nx_request_result",
                "nx_deadline_finite_after", "nx_time_now_us",
                "nx_stm32_sdram_prepare", "nx_stm32_sdram_stop",
                "nx_stm32_sdram_bus_ops", "nx_stm32_sdram_graphics_attach",
                "nx_stm32_sdram_graphics_check", "nx_stm32_sdram_graphics_detach",
                "nx_stm32_sdram_graphics_overlaps",
            })
        return frozenset(symbols)
    if specification.scenario == "f4_sai":
        return frozenset({"nx_platform_start", "nx_platform_stop",
                          "nx_factory_audio", "nx_audio_port_layout",
                          "nx_frame_layout_audio", "nx_stm32_sai_ops",
                          "nx_stm32_sai_prepare", "HAL_SAI_Init", "SAI1_IRQHandler"})
    return SERVICE_SYMBOLS


def service_scope(specification):
    """Describe the executed software boundary without physical claims."""
    if specification.scenario in {"foc_control", "motor_control"}:
        cycle = ("Axis reference handoff to Drive, calibrated phase currents, "
                 "phase-shunt planning and final voltage tracking"
                 if specification.scenario == "foc_control" else
                 "fixed-profile motor duty calculation and Axis command adoption")
        return (f"Public C11 synthetic {cycle}. Native execution or F407 ARM "
                "link and resources. No physical power stage, motor, sampling "
                "aperture, measured timing or HIL qualification.")
    if specification.scenario == "f4_power_stage":
        return ("Selected F407 paired, fixed-slot shared-ADC or edge DC-link "
                "provider source closure, strong factory and cold lifecycle "
                "ARM link and resources only. No live control session is "
                "started. No physical current sampling, motor actuation, "
                "measured timing, stack high-water mark or HIL qualification.")
    if specification.scenario == "smart_components":
        return ("Public C11 device and protocol adapter "
                "metadata/rejected admission. No sensor, signing or CANopen "
                "node is started. Native execution or F407 ARM linkage and "
                "resources only; no hardware, network or timing qualification.")
    if specification.scenario == "f4_freertos_stop":
        return ("Selected F407 FreeRTOS lowpower/timebase STOP adapter and "
                "external LSE software reference; public C11 linkage, strong "
                "hook/kernel ABI and resources only. No scheduler, physical "
                "STOP, oscillator accuracy, wake latency or HIL execution.")
    if specification.scenario == "mcuboot_swap":
        return ("Separate F407ZG scratch-profile boot ARM link with explicit "
                "128/384/384/128KiB layout and public test key. Linkage and "
                "resources only; actual reset, signed-image handoff, power "
                "loss, physical Flash and timing remain unexecuted. Single "
                "bank writes/erases do not preserve real-time execution.")
    if specification.scenario == "common_components":
        return ("Explicit selected common-component source profile: public "
                "arithmetic, metadata/admission, RTT and read-only Shell. "
                "Database/filesystem negative admission establishes no media "
                "I/O or persistence. Native execution or F407 ARM linkage and "
                "resources only; no hardware execution, stack or timing result.")
    if specification.scenario == "f4_power":
        return ("Selected exact F411/F446/F479 HSI96/168 System plus RTC primary "
                "crystal LSE and explicit static ClockDomain owner; public C11 link, "
                "resources and method retention only. No physical power entry, "
                "oscillator accuracy, RTC retention, wake latency, reset or HIL execution.")
    if specification.scenario == "f4_qspi_mapped":
        return ("Selected F479NI/W25Q128JVSIQ CPU_READ mapping under explicit "
                "reader slots and unique owner; ARM C11 link, resources and "
                "method retention only. No XIP, DMA reader, physical memory, "
                "pin wiring, fitted suffix or HIL qualification.")
    if specification.scenario == "f4_sdio_hs":
        return ("Selected F407 HSE8 PLL150/PLLQ75 with 37.5 MHz four-bit SDR "
                "SD high-speed or MMC HS52; ARM C11 link, resources and "
                "method retention only. No physical card, electrical margin, "
                "throughput, power entry or HIL qualification.")
    if specification.scenario == "f4_gpio":
        return ("Same public logical GPIO consumer on exact F407ZG and F479NI "
                "software routes; ARM C11 link, resources and method retention "
                "only. No physical Board, output waveform, startup execution, "
                "measured timing or HIL qualification.")
    if specification == F103RB_CONSUMER:
        return ("STM32F103RBT6 baremetal with GPIO and USART2 IRQ. "
                "Cortex-M3 C11 link, retained methods and image resources. "
                "Physical startup and I/O were not executed.")
    if specification.scenario == "f4_family":
        return ("Selected exact F4 internal HSI16/CRC C11 link, "
                "resources and method retention only. No external PCB, "
                "startup execution, measured stack or physical timing.")
    if specification.scenario == "f4_graphics_sdram":
        return ("Selected F479NI two-buffer public DMA2D to LTDC replacement "
                "and restart composition with an "
                "explicit graphics-owned SDRAM endpoint; ARM C11 link, "
                "resources and graphics-memory bridge retention only. "
                "No physical SDRAM, panel, startup execution, bandwidth, "
                "measured stack or physical timing qualification.")
    if specification.scenario == "f4_capture_audio":
        return ("Selected F407 finite RAW frame session with independent "
                "consumer loans through producer stop; ARM C11 link, resources "
                "and method retention only. No physical camera execution, "
                "seamless frames, bandwidth or measured stack qualification.")
    if specification.scenario == "f4_graphics" and specification.assembly != "image-only.toml":
        return ("Selected F479NI two-buffer public DMA2D to LTDC replacement "
                "and restart composition in main SRAM; ARM C11 link, resources "
                "and method retention only. No physical display execution, "
                "bandwidth or measured stack qualification.")
    if specification.scenario in {"f4_crypto", "f4_sdram", "f4_graphics",
                                   "f4_sai", "f4_qspi"}:
        return ("Selected exact F4 public factory C11 link, resources and "
                "method retention only. No physical hardware execution, "
                "memory validation, cryptographic known-answer qualification, "
                "measured stack or physical timing.")
    if specification.scenario == "loaned_rx":
        return ("Selected 2-slot/4-piece RX profile and two 512-byte spare pbufs; "
                "ARM link/resource observation only. No physical MAC/PHY, packet "
                "execution or usable randomness. No measured stack or timing.")
    if specification.scenario == "mcuboot_control":
        return (("Positive official trailer calls on the public nonpersistent "
                 "Native NOR model. " if not specification.arm else
                 "ARM control link; NULL operation prevents persistent access. ")
                + "No physical Flash or image authentication. "
                "No measured stack or timing; no reset or rollback qualification.")
    if specification.scenario == "mcuboot_boot":
        return ("Separate full boot ARM link with an attributed public test key "
                "and one explicit layout. No image authentication execution, "
                "physical Flash, handoff, reset or rollback qualification. "
                "No physical execution. No measured stack or timing.")
    if specification.scenario == "image_window":
        return ("Executable window only; no bootloader, signing, activation "
                "or physical execution. No measured stack or timing.")
    if specification.scenario == "device_tmp117":
        return ("Software I2C endpoint model only; Native runtime or ARM link. "
                "No physical sensor, bus, measured stack or timing.")
    if specification.scenario == "smbus":
        return ("Public packet PEC adapter and generated asynchronous I2C "
                "binding; ARM link only. No physical bus/device, SMBTYPE, "
                "SMBus timeout/ALERT or protocol compliance qualification. "
                "No measured stack or timing.")
    return (("Public CA only; no client identity, authenticated connection "
             "or broker exchange. "
             if specification.scenario == "secure_services" else "")
            + "Canonical SDK scenario and linked implementation only; "
            "no measured stack, timing, physical network or Flash.")


def check_compile_source(entry):
    """Bind the compiler's source argument to the declared compile database row."""
    argv = entry.get("arguments") or shlex.split(entry["command"])
    if argv.count("-c") != 1 or argv[-1] == "-c":
        raise ValueError("Service compile row has no unique -c source")
    selected = Path(argv[argv.index("-c") + 1])
    if not selected.is_absolute():
        selected = Path(entry["directory"]) / selected
    if selected.resolve() != Path(entry["file"]).resolve():
        raise ValueError("Service compile row source and -c disagree")


def check_service_compiles(commands, public, sdk, resolved, specification, *,
                           cpp_source=None):
    """Audit actual C11/CPU/ABI argv and the narrow public-only API boundary."""
    eeprom = isinstance(specification, EEPROMConsumer)
    kernel_includes = (() if eeprom or specification.scenario != "f4_freertos_stop" else
        tuple(Path(sdk) / "ext/freertos" / directory for directory in
              ("include", "portable/GCC/ARM_CM4F")))
    for entry in public:
        if eeprom:
            check_compile_source(entry)
        argv = entry.get("arguments") or shlex.split(entry["command"])
        # Public-only callers may not opt into either supplier's storage layout.
        private = tuple(root / "components/protocols/mcuboot" / directory
                        for root in (Path(sdk), Path(__file__).resolve().parents[2])
                        for directory in ("port", "profile"))
        private += tuple(root / "ext" for root in
                         (Path(sdk), Path(__file__).resolve().parents[2]))
        if ((not kernel_includes and
             any(str(sdk / "ext") in argument for argument in argv)) or
                private_compile_inputs(entry, sdk, private,
                                       public_includes=kernel_includes) or
                any(argument.split("=")[0] == "-DNEXUS_LWIP_LOANED_RX"
                    or (argument == "-D" and index + 1 < len(argv) and
                        argv[index + 1].split("=")[0] == "NEXUS_LWIP_LOANED_RX")
                    for index, argument in enumerate(argv))):
            raise ValueError("Service private inputs leaked into product")
    family = (specification.package if eeprom else
              "stm32f1" if specification == F103RB_CONSUMER else "stm32f4")
    cpu, fpu, float_abi = (("cortex-m3", "none", "soft") if family == "stm32f1"
                           else ("cortex-m4", "fpv4-sp-d16", "hard"))
    expected = set()
    if specification.arm:
        expected.update({f"-mcpu={cpu}", "-mthumb", f"-mfloat-abi={float_abi}", "-fshort-enums"})
        if fpu != "none":
            expected.add(f"-mfpu={fpu}")
    if (resolved.get("enum_abi") != ("short-enums" if specification.arm
                                    else "native-int")):
        raise ValueError("Service enum ABI differs from its profile")
    if specification.arm and (resolved.get("soc_family") != family or
            resolved.get("cpu", {}).get("arch") != cpu or
            resolved["cpu"].get("float_abi") != float_abi or
            resolved["cpu"].get("fpu") != fpu):
        raise ValueError("Service CPU ABI differs from its profile")
    for entry in commands:
        path = Path(entry["file"])
        cpp = path.suffix in {".cpp", ".cc", ".cxx", ".C"}
        if cpp and (not eeprom or path != cpp_source):
            raise ValueError("Service firmware must remain C11")
        if not cpp and path.suffix != ".c":
            continue
        argv = entry.get("arguments") or shlex.split(entry["command"])
        standard = [item for item in argv if item.startswith("-std=")]
        if cpp:
            if (standard != ["-std=c++17"] or not {"-fno-rtti", "-fno-exceptions"} <= set(argv)
                    or {"-frtti", "-fexceptions"}.intersection(argv)):
                raise ValueError("EEPROM consumer requires the embedded C++17 policy")
        elif standard != ["-std=c11"]:
            raise ValueError("Service requires actual C11 translation units")
        options = {item for item in argv if item.startswith((
            "-mcpu=", "-mfpu=", "-mfloat-abi=")) or item in {
                "-mthumb", "-marm", "-fshort-enums", "-fno-short-enums"}}
        if options != expected:
            raise ValueError("Service compiled CPU/enum ABI differs")


def check_service_image(sdk, source, build, specification, run_checked):
    """Check one exact scenario, real runtime or ARM resources, and retention."""
    specification = service_profile(specification)
    if (build / "resolved-sdk.txt").read_text() != str(sdk):
        raise ValueError("Service consumer resolved another source SDK")
    verification = service_directory(sdk, specification)
    canonical = verification / specification.assembly
    canonical_sources = service_sources(sdk, specification)
    secure = specification.scenario == "secure_services"
    split = specification.scenario in {"secure_services", "common_components", "smart_components", "loaned_rx",
                                       "mcuboot_control"}
    boot = specification.scenario in {"mcuboot_boot", "mcuboot_swap"}
    if ((source / "assembly.toml").read_bytes() != canonical.read_bytes()
            or any((source / name).read_bytes() != path.read_bytes()
                   for name, path in canonical_sources.items())):
        raise ValueError("Service consumer differs from the canonical scenario")
    if specification.name == "native mcuboot control":
        native_model_composition(sdk, (canonical, *canonical_sources.values()))
    inputs = {"assembly": source / "assembly.toml",
              "private_probe": source / "private_headers.c",
              "sdk_manifest": sdk / ".nexus-source-sdk.json",
              "compile_commands": build / "compile_commands.json"}
    if specification.scenario != "common_services":
        inputs.update({"consumer/" + name: source / name
                       for name in canonical_sources})
    else:
        inputs["public_source"] = source / "main.c"
    config = Path((build / "resolved-config.txt").read_text())
    if config != build / "nexus/generated":
        raise ValueError("Service configuration directory is not canonical")
    inputs.update(resolved=config / "resolved.json", bindings=config / "bindings.c")
    resolved = json.loads((config / "resolved.json").read_text())
    if specification == F103RB_CONSUMER and (
            resolved.get("part") != "STM32F103RBT6" or resolved.get("backend") != "baremetal"):
        raise ValueError("F103RB reference resolved a different part or backend")
    if specification.scenario.startswith("f4_"):
        board = next(path for name, path in canonical_sources.items()
                     if name.endswith("/board.json"))
        if resolved.get("part") != json.loads(board.read_text())["soc"]:
            raise ValueError("F4 reference resolved another exact part")
    native = resolved.get("cpu", {}).get("arch") == "native"
    backend = ("freertos" if specification.scenario == "f4_freertos_stop" else
               "baremetal" if specification.arm else "native")
    if native == specification.arm or resolved.get("backend") != backend:
        raise ValueError("Service consumer differs from its reviewed domain")
    commands = json.loads((build / "compile_commands.json").read_text())
    products = ({source / "private_headers.c"} if boot else
                {source / ("application.c" if split else "main.c"),
                 source / "private_headers.c"})
    if not boot:
        # Canonical helper C retains the same public boundary as its caller.
        products.update(source / name for name in canonical_sources
                        if Path(name).suffix == ".c" and name != "composition.c")
    owned = products | ({source / "composition.c"} if split else set())
    if boot:
        owned.update({source / "main.c", source / "public_key.c"})
    public = [entry for entry in commands
              if Path(entry["file"]).resolve() in products]
    composition_includes = ()
    if specification.scenario == "common_services":
        composition_includes = (
            Path(sdk).resolve() / "components/protocols/network/port",)
    if (len(public) != len(products) or
            {Path(entry["file"]).resolve() for entry in public} != products or
            any(private_compile_inputs(entry, sdk,
                    composition_includes=composition_includes)
                for entry in public)):
        raise ValueError("Service consumer private inputs leaked into product")
    if split:
        if sum(Path(entry["file"]).resolve() == source / "composition.c"
               for entry in commands) != 1:
            raise ValueError("Service composition has no unique compile row")
    for path in owned:
        if sum(Path(entry["file"]).resolve() == path for entry in commands) != 1:
            raise ValueError("Service owned source has no unique compile row")
    if specification.scenario != "common_services":
        check_service_compiles(commands, public, sdk, resolved, specification)
    for entry in commands:
        file = Path(entry["file"]).resolve()
        if (not file.is_relative_to(sdk) and file not in owned
                and file != config / "bindings.c"):
            raise ValueError("Service compilation consumed an unreviewed source")
        if file in owned or file == config / "bindings.c":
            check_compile_source(entry)
    if sum(Path(entry["file"]).resolve() == config / "bindings.c"
           for entry in commands) != 1:
        raise ValueError("Service generated bindings have no unique compile row")
    suffix = ".elf" if specification.arm else ""
    executable = build / "bin" / ("installed_services" + suffix)
    with regular_file(executable).open("rb") as stream:
        header = stream.read(20)
    expected = (b"\x7fELF\x01\x01", b"\x28\x00") if specification.arm else (
        b"\x7fELF\x02\x01", b"\x3e\x00")
    if len(header) != 20 or header[:6] != expected[0] or header[18:20] != expected[1]:
        raise ValueError("Service image differs from its reviewed ELF domain")
    inputs["elf"] = executable
    before = {name: file_identity(path) for name, path in inputs.items()}
    runtime = None
    resources_identity = retention_identity = None
    required = service_requires_retention(specification, resolved["controllers"])
    if specification.arm:
        resources_path = build / "bin/installed_services.resources.json"
        resources = json.loads(resources_path.read_text())
        if (resources["status"] != "passed" or resources["violations"] or
                resources["elf"] != before["elf"] or
                resources["resolved"] != before["resolved"]):
            raise ValueError("Service resource/configuration binding failed")
        resources_identity = file_identity(resources_path)
        retention_path = build / "provider-retention.json"
        retention_command = [sys.executable, "-B",
                     str(sdk / "tools/measurement/retention.py"),
                     "--elf", str(executable), "--bindings",
                     str(config / "bindings.c"), "--resolved",
                     str(config / "resolved.json"), "--output", str(retention_path)]
        if secure:
            retention_command += ["--component-owner", "f407-secure-services",
                                  "--consumer", str(source / "application.c")]
        if required:
            run_checked(retention_command)
        retained = json.loads(retention_path.read_text()) if required else None
        if retained is not None and (retained["status"] != "passed" or
                retained["elf"] != before["elf"]):
            raise ValueError("Service provider retention failed")
        if secure and (
                retained.get("kind") != "linked_component_owner_retention" or
                retained.get("owner_profile") != "f407-secure-services" or
                retained.get("consumer") != before["consumer/application.c"]):
            raise ValueError("Secure service component retention identity differs")
        retention_identity = (file_identity(retention_path)
                              if retained is not None else None)
    else:
        runtime = run_checked([str(executable)])
        if runtime.returncode:
            raise ValueError("Service canonical runtime failed")
    observed = run_checked(["arm-none-eabi-nm" if specification.arm else "nm",
                            "-S", "--defined-only", "--format=posix",
                            str(executable)])
    if observed.returncode or len(observed.stdout) > 4 * 1024 * 1024:
        raise ValueError("Service symbol observation failed or exceeded its bound")
    required_symbols = service_symbols(specification)
    forbidden = {"libc_heap": [], "cpp_runtime": []}
    if specification.scenario != "common_services" and specification.arm:
        from tools.measurement.retention import secure_forbidden_symbols
        forbidden = secure_forbidden_symbols({line.split()[0] for line in
            observed.stdout.splitlines() if line.split()})
        if any(forbidden.values()):
            raise ValueError("Service retained libc heap or C++ runtime")
    symbols = {}
    for line in observed.stdout.splitlines():
        fields = line.split()
        if not fields or fields[0] not in required_symbols:
            continue
        if (len(fields) != 4 or fields[0] in symbols or
                re.fullmatch(r"[0-9a-fA-F]+", fields[2]) is None or
                re.fullmatch(r"[0-9a-fA-F]+", fields[3]) is None):
            raise ValueError("Service symbol identity is ambiguous")
        symbols[fields[0]] = {"type": fields[1], "address": int(fields[2], 16),
                              "size": int(fields[3], 16)}
    if set(symbols) != required_symbols or any(not value["size"]
                                            for value in symbols.values()):
        raise ValueError("Service implementation retention is incomplete")
    if before != {name: file_identity(path) for name, path in inputs.items()}:
        raise ValueError("Service observation inputs changed during execution")
    return {"kind": "source-sdk-service-observation", "status": "passed",
            "name": specification.name, "domain": specification.domain,
            "physical_status": "not_executed", "inputs": before,
            "runtime_executed": runtime is not None, "symbols": symbols,
            "resources": resources_identity, "retention": retention_identity,
            **({"forbidden_symbols": forbidden}
               if specification.scenario != "common_services"
               and specification.arm else {}),
            "scope": service_scope(specification)}


def verify_eeprom(prefix, output, specification, identity, run_checked, *, fixture=False):
    """Build one C application and the C++ ABI consumer from installed sources."""
    if specification not in EEPROM_CONSUMERS:
        raise ValueError("Unreviewed EEPROM source selection")
    sdk = prefix / "share/nexus/src"
    source = output / (specification.name + " source")
    build = output / (specification.name + " build")
    files = {name: sdk / EEPROM_DIRECTORY / name for name in EEPROM_SOURCES}
    # Preserve authored board_package paths in a standalone project.
    files[specification.assembly] = sdk / specification.assembly
    if specification.board:
        files[specification.board] = sdk / specification.board
    source.mkdir()
    run_checked(["git", "init", "--quiet", str(source)])
    inputs = {}
    for name, path in files.items():
        destination = source / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(regular_file(path), destination)
        inputs[name] = file_identity(destination)
        if identity["files_sha256"][path.relative_to(sdk).as_posix()] != inputs[name]["sha256"]:
            raise ValueError("EEPROM consumer differs from the installed source")
    command = ["cmake", "-S", str(source), "-B", str(build), "-G", "Ninja",
               "-DCMAKE_BUILD_TYPE=Release", f"-DNexus_DIR={prefix / 'lib/cmake/Nexus'}",
               f"-DNEXUS_ASSEMBLY_FILE={source / specification.assembly}",
               "-DNEXUS_EXPECTED_SOURCE_REVISION=" + identity["source_revision"]]
    if specification.arm:
        command.append(f"-DCMAKE_TOOLCHAIN_FILE={sdk / 'cmake/toolchains/arm-gcc.cmake'}")
    else:
        command.append("-DNEXUS_TEST_SUPPORT=ON")
    if fixture:
        command.append("-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON")
    run_checked(command)
    run_checked(["cmake", "--build", str(build), "--parallel", "1", "--target",
                 "eeprom_c", "eeprom_cpp"])
    config = build / "nexus/generated"
    if ((build / "resolved-sdk.txt").read_text() != str(sdk)
            or (build / "resolved-config.txt").read_text() != str(config)):
        raise ValueError("EEPROM consumer resolved an unexpected SDK or build directory")
    inputs["sdk_manifest"] = file_identity(sdk / ".nexus-source-sdk.json")
    inputs["compile_commands"] = file_identity(build / "compile_commands.json")
    inputs["resolved"] = file_identity(config / "resolved.json")
    inputs["bindings"] = file_identity(config / "bindings.c")
    resolved = json.loads((config / "resolved.json").read_text())
    if (resolved["soc_family"] != specification.package or resolved["part"] != specification.part
            or resolved["backend"] != ("baremetal" if specification.arm else "native")
            or len(resolved["controllers"]) != 1 or len(resolved["devices"]) != 1
            or resolved["controllers"][0]["mode"] != "poll-messages"
            or resolved["devices"][0]["id"] != "eeprom"
            or resolved["devices"][0]["address"] != 0x50):
        raise ValueError("EEPROM assembly resolved another device or backend")
    commands = json.loads((build / "compile_commands.json").read_text())
    public = []
    bindings = []
    for row in commands:
        path = Path(row["file"]).resolve()
        if path.is_relative_to(source):
            public.append(row)
        elif path == config / "bindings.c":
            bindings.append(row)
        elif not path.is_relative_to(sdk):
            raise ValueError("EEPROM build compiled a source outside the consumer and SDK")
    expected = [source / name for name in ("application.c", "application.c", "main.c", "main.cpp")]
    if sorted(Path(row["file"]).resolve() for row in public) != expected or len(bindings) != 1:
        raise ValueError("EEPROM bindings, application and both language consumers must compile")
    check_compile_source(bindings[0])
    check_service_compiles(commands, public, sdk, resolved, specification,
                           cpp_source=source / "main.cpp")
    images = {}
    for language in ("c", "cpp"):
        target = "eeprom_" + language
        executable = build / "bin" / (target + (".elf" if specification.arm else ""))
        image = {"elf": file_identity(executable)}
        if specification.arm:
            for suffix in ("bin", "map", "resources.json"):
                image[suffix] = file_identity(build / "bin" / f"{target}.{suffix}")
            retention = build / f"{target}-retention.json"
            run_checked([sys.executable, "-B", str(sdk / "tools/measurement/retention.py"),
                         "--elf", str(executable), "--bindings", str(config / "bindings.c"),
                         "--resolved", str(config / "resolved.json"), "--output", str(retention)])
            image["retention"] = file_identity(retention)
            for key in ("resources.json", "retention"):
                report = json.loads(Path(image[key]["path"]).read_text())
                if (report["status"] != "passed" or report.get("violations")
                        or report["elf"] != image["elf"] or report["resolved"] != inputs["resolved"]):
                    raise ValueError("EEPROM observation differs from its image or configuration")
        else:
            run_checked([str(executable)])
        observed = run_checked(["arm-none-eabi-nm" if specification.arm else "nm",
                                "--defined-only", "--format=posix", str(executable)])
        symbols = {line.split()[0] for line in observed.stdout.splitlines() if line.split()}
        if not {"nx_at24c02_init", "nx_at24c02_read", "nx_at24c02_stop",
                "nx_factory_i2c_device", "read_eeprom"}.issubset(symbols):
            raise ValueError("EEPROM application lost a required implementation")
        if specification.arm:
            from tools.measurement.retention import secure_forbidden_symbols
            if any(secure_forbidden_symbols(symbols).values()):
                raise ValueError("EEPROM application retained heap or C++ runtime")
        images[language] = image
    for item in [*inputs.values(), *(item for image in images.values() for item in image.values())]:
        if file_identity(item["path"]) != item:
            raise ValueError("EEPROM inputs changed during observation")
    return {"name": specification.name, "part": specification.part, "status": "passed",
            "inputs": inputs, "images": images, "runtime_executed": not specification.arm,
            "physical_status": "not_executed"}


def positive_parallel(value):
    """Require a canonical positive job count, without a policy maximum."""
    try:
        return process.positive_integer(value, "parallel")
    except ValueError as error:
        raise argparse.ArgumentTypeError(str(error)) from error


def check_base_images(sdk, source, build, arm, run_checked):
    """Bind the independent C and C++ programs to this build's inputs."""
    database = build / "compile_commands.json"
    inputs = {"compile_commands": file_identity(database),
              "resolved": file_identity(build / "nexus/generated/resolved.json")}
    public = [entry for entry in json.loads(database.read_bytes())
              if Path(entry["file"]).name in {"main.c", "main.cpp"}]
    if sorted(Path(entry["file"]) for entry in public) != [
            source / "main.c", source / "main.cpp"]:
        raise ValueError("Both base consumer translation units must compile")
    if any(private_compile_inputs(entry, sdk) for entry in public):
        raise ValueError("Private implementation input leaked into product source")
    images = {}
    for language in ("c", "cpp"):
        target = "installed_" + language
        executable = build / "bin" / (target + (".elf" if arm else ""))
        image = {"elf": file_identity(executable)}
        if arm:
            for suffix in ("bin", "map", "resources.json"):
                image[suffix] = file_identity(executable.with_suffix("." + suffix))
            budget = json.loads(Path(image["resources.json"]["path"]).read_bytes())
            if (budget["status"] != "passed" or budget.get("violations")
                    or budget["elf"] != image["elf"] or budget["resolved"] != inputs["resolved"]):
                raise ValueError("MCU consumer resource/configuration binding failed")
        else:
            run_checked([str(executable)])
        images[language] = image
    for item in [*inputs.values(), *(item for image in images.values() for item in image.values())]:
        if file_identity(item["path"]) != item:
            raise ValueError("Base inputs changed during observation")
    return {"inputs": inputs, "images": images}


def verify_consumer(kind, specification, prefix, output, identity, run_checked):
    """Execute one complete independent chain from the shared transport plan."""
    sdk = prefix / "share/nexus/src"
    if kind == "base":
        name, arm, chip = specification
        source, build, command = prepare_consumer(
            prefix, output, name, run_checked, arm=arm, chip=chip,
            expected_revision=identity["source_revision"])
        run_checked(command)
        run_checked(["cmake", "--build", str(build), "--parallel", "1",
                     "--target", "installed_c", "installed_cpp"])
        return check_base_images(sdk, source, build, arm, run_checked)
    elif kind == "at24c02":
        return verify_eeprom(prefix, output, specification, identity, run_checked)
    elif kind == "services":
        source, build, command = prepare_service_consumer(
            prefix, output, specification, run_checked,
            expected_revision=identity["source_revision"])
        run_checked(command)
        target = "installed_services"
        run_checked(["cmake", "--build", str(build), "--parallel", "1",
                     "--target", target])
        return check_service_image(sdk, source, build, specification, run_checked)
    elif kind == "selected":
        name, assembly, smoke = specification
        source, build, command = prepare_selected_consumer(
            prefix, output, name, assembly, smoke, run_checked,
            expected_revision=identity["source_revision"])
        run_checked(command)
        run_checked(["cmake", "--build", str(build), "--parallel", "1",
                     "--target", "installed_selected"])
        image = check_selected_image(sdk, source, build, run_checked,
                                     specification=specification)
        image.update({"name": name, "assembly": str(sdk / assembly)})
        return image
    else:
        raise ValueError("Unknown consumer plan domain")


class ConsumerCancelled(Exception):
    """A peer already failed; this chain must stop without replacing its cause."""


class ConsumerCommandError(ValueError):
    """Retain a real command failure, separately from coordinator cancellation."""

    def __init__(self, record, output):
        self.exit_code = record["exit_code"]
        if (self.exit_code == 130 and
                isinstance(record.get("child_returncode"), int) and
                record["child_returncode"] > 0):
            self.exit_code = record["child_returncode"]
        super().__init__(f"Consumer command failed; see {output / record['log']}")


def select_consumers(plan, names):
    """Filter the maintained plan in canonical order before touching output."""
    if not names:
        return plan
    wanted = set(names)
    unknown = wanted - {consumer_name(*item) for item in plan}
    if unknown:
        raise ValueError("Unknown SDK consumer: " + ", ".join(sorted(unknown)))
    return tuple(item for item in plan if consumer_name(*item) in wanted)


def consumers_for_changes(plan, paths):
    """Known fixture owners narrow the SDK plan; shared inputs expand it."""
    from tools.dev.change_paths import classify
    classify(paths)
    names = set()
    for path in paths:
        parts = PurePosixPath(path).parts
        if parts[:3] == ("cmake", "package", "verification") and len(parts) >= 5:
            scenario = parts[3]
        elif parts[:4] == ("components", "devices", "tmp117", "src"):
            scenario = "device_tmp117"
        else:
            return plan, "full SDK plan for " + path
        matched = {spec.name for kind, spec in plan
                   if kind == "services" and spec.scenario == scenario}
        if not matched:
            return plan, "full SDK plan for " + path
        names.update(matched)
    return select_consumers(plan, names), "changed SDK consumer inputs"


def archive_sdk(prefix, output, scratch):
    """Re-open a normalized source archive before running any consumer."""
    sdk = prefix / "share/nexus/src"
    version = load_policy(sdk)["semantic_version"]
    manifest = sdk / ".nexus-source-sdk.json"
    identity = json.loads(regular_file(manifest).read_bytes())
    expected = {manifest, *(sdk / path for path in identity["files_sha256"]),
                *(prefix / path for path in identity["package_files_sha256"])}
    name = f"nexus-source-sdk-{version}"
    target = output / (name + ".tar.gz")
    staged = scratch / target.name
    with staged.open("xb") as raw, gzip.GzipFile(
            filename="", fileobj=raw, mode="wb", compresslevel=6, mtime=0) as compressed, \
            tarfile.open(fileobj=compressed, mode="w") as archive:
        for path in sorted(prefix.rglob("*")):
            if path.is_dir() and not path.is_symlink():
                continue
            with regular_file(path, nonempty=False).open("rb") as stream:
                if path not in expected:
                    raise ValueError("SDK archive would include an unreviewed file")
                expected.remove(path)
                metadata = os.fstat(stream.fileno())
                member = tarfile.TarInfo(name + "/" + path.relative_to(prefix).as_posix())
                member.mode = 0o755 if metadata.st_mode & 0o111 else 0o644
                member.size = metadata.st_size
                archive.addfile(member, stream)
    if expected:
        raise ValueError("SDK archive is missing a required file")
    # The only accepted input here is the just-written archive. Reject any
    # unexpected member type before extracting to a fresh temporary directory.
    with tarfile.open(staged, "r:gz") as archive:
        for member in archive:
            path = PurePosixPath(member.name)
            if (not member.isfile() or path.parts[:1] != (name,)
                    or ".." in path.parts or path.as_posix() != member.name):
                raise ValueError("SDK archive contains an unexpected member")
            destination = scratch / path
            destination.parent.mkdir(parents=True, exist_ok=True)
            with archive.extractfile(member) as source, destination.open("xb") as out:
                shutil.copyfileobj(source, out)
            destination.chmod(member.mode & 0o755)
    # Keep the verified prefix with its receipts. Later support queries need
    # the exact inputs recorded in resolved.json, even after scratch cleanup.
    relocated = output / "relocated sdk"
    (scratch / name).rename(relocated)
    shutil.copyfile(staged, target)
    identity = file_identity(target)
    if identity["sha256"] != file_identity(staged)["sha256"]:
        raise ValueError("SDK archive changed during delivery")
    return relocated, identity


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", required=True, type=Path)
    parser.add_argument("--archive", action="store_true",
                        help="retain a normalized tar.gz and verify its unpacked bytes")
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--parallel", type=positive_parallel,
                        help="Total concurrent consumer jobs; default inherits "
                             "NEXUS_BUILD_JOBS/CMAKE_BUILD_PARALLEL_LEVEL or 2; "
                             "each child build uses one job")
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--changed-path", action="append", metavar="PATH",
                           help="select consumers by changed input; repeat for both rename sides")
    selection.add_argument("--consumer", action="append", metavar="NAME",
                        help="select a named consumer; repeat for multiple chains")
    args = parser.parse_args(argv)
    try:
        select_consumers(consumer_plan(FULL_CONSUMER_PACKAGES), args.consumer)
        args.parallel = process.parallel_jobs(os.environ, requested=args.parallel)
        timeout = process.command_timeout(os.environ, default=180)
    except ValueError as error:
        parser.error(str(error))
    prefix, output = args.prefix.absolute(), args.output.absolute()
    records = []
    report = {"schema_version": 1, "kind": "source_sdk_consumer_verification",
              "consumer_policy": CONSUMER_POLICY,
              "prefix": str(prefix), "status": "failed",
              "physical_status": "not_executed", "commands": records,
              "selected_images": [], "service_images": [],
              "parallel_jobs": args.parallel, "timeout_seconds": timeout}
    output_prepared = False
    scratch = None
    cancel = threading.Event()
    failure_lock = threading.Lock()
    failures = []

    def remember_failure(index, error):
        failure = {"consumer_index": index, "error": str(error),
                   "exit_code": getattr(error, "exit_code", None)}
        with failure_lock:
            failures.append(failure)
            cancel.set()
        return failure

    def command_runner(index, commands):
        def run_checked(command):
            if cancel.is_set():
                raise ConsumerCancelled("Consumer cancelled after an earlier failure")
            phase = len(commands)
            log = output / f"command-{index:02d}-{phase:02d}.log"
            environment = clean_environment()
            # The worker owns one global job, including nested configure/check
            # tools. NEXUS_BUILD_JOBS takes precedence in the shared runner.
            environment.update(NEXUS_BUILD_JOBS="1",
                               CMAKE_BUILD_PARALLEL_LEVEL="1",
                               CTEST_PARALLEL_LEVEL="1")
            result = process.run(command, cwd=Path.cwd(), env=environment,
                                 log=log, timeout=timeout,
                                 stage="source-sdk-consumer",
                                 cancel_event=cancel)
            receipt = json.loads(result.receipt_path.read_text())
            record = {"argv": [str(value) for value in command],
                      "exit_code": result.returncode, "log": log.name,
                      "consumer_index": index, "phase_index": phase,
                      "allocated_jobs": 1,
                      "receipt": str(result.receipt_path.relative_to(output)),
                      **{key: receipt[key] for key in (
                          "started_ns", "finished_ns", "duration_seconds",
                          "outcome", "child_returncode", "withdrawal_complete")}}
            commands.append(record)
            if result.returncode:
                if (result.returncode == 130 and cancel.is_set() and
                        not (receipt.get("child_returncode") is not None and
                             receipt["child_returncode"] > 0)):
                    raise ConsumerCancelled(
                        "Running consumer withdrawn after an earlier failure")
                raise ConsumerCommandError(record, output)
            if not receipt["withdrawal_complete"]:
                raise ValueError("Consumer process withdrawal was incomplete")
            return result
        return run_checked

    try:
        if (prefix.resolve() != prefix or output.resolve() != output or
                output.is_relative_to(prefix) or prefix.is_relative_to(output)):
            raise ValueError("Consumer SDK and output must be canonical and disjoint")
        if output.exists():
            if not (output / ".nexus-sdk-consumer-check").is_file():
                raise ValueError(
                    "Existing output is not an owned consumer verification bundle")
            shutil.rmtree(output)
        output.mkdir(parents=True)
        (output / ".nexus-sdk-consumer-check").write_text(
            "owned SDK consumer verification\n")
        output_prepared = True
        sdk = prefix / "share/nexus/src"
        verify_sdk = [sys.executable, "-B",
                      str(sdk / "cmake/package/package_source_sdk.py"),
                      "--verify", str(sdk)]
        command_runner(0, records)(verify_sdk)
        manifest_data = regular_file(sdk / ".nexus-source-sdk.json").read_bytes()
        identity = json.loads(manifest_data)
        if identity["publishable"] is not True or identity["source_dirty"]:
            raise ValueError(
                "Formal consumer verification requires a publishable committed "
                "source SDK")
        manifest = output / "source-sdk-manifest.json"
        manifest.write_bytes(manifest_data)
        report["manifest"] = file_identity(manifest)
        if args.archive:
            scratch = tempfile.TemporaryDirectory(prefix="nexus-archive-", dir=output)
            prefix, report["archive"] = archive_sdk(prefix, output, Path(scratch.name))
            sdk = prefix / "share/nexus/src"
            report["prefix"] = str(prefix)
            verify_sdk = [sys.executable, "-B", str(sdk / "cmake/package/package_source_sdk.py"),
                          "--verify", str(sdk)]
            command_runner(0, records)(verify_sdk)
            if file_identity(sdk / ".nexus-source-sdk.json")["sha256"] != report["manifest"]["sha256"]:
                raise ValueError("Archived SDK differs from the committed export")
        profile = identity["profile"]
        report["profile"] = profile
        full_plan = consumer_plan(profile["packages"], host_support=profile["host_support"])
        if not full_plan:
            raise ValueError("Installed source SDK has no maintained public consumer")
        if args.changed_path:
            plan, selection_reason = consumers_for_changes(full_plan, args.changed_path)
        else:
            plan = select_consumers(full_plan, args.consumer)
            selection_reason = "explicit consumer name" if args.consumer else "complete plan"
        report["scope"] = ("selected-consumers" if args.consumer or len(plan) < len(full_plan)
                           else "full-consumers")
        report["selection_reason"] = selection_reason
        report["source_revision"] = identity["source_revision"]
        report["source_tree"] = identity["source_tree"]
        results = [None] * len(plan)
        local_records = [[] for _ in plan]
        workers = min(args.parallel, len(plan))
        report["consumer_workers"] = workers

        def work(position):
            kind, specification = plan[position]
            name = consumer_name(kind, specification)
            outcome = {"consumer_index": position + 1, "name": name,
                       "status": "cancelled"}
            try:
                if cancel.is_set():
                    raise ConsumerCancelled("Consumer cancelled before admission")
                image = verify_consumer(kind, specification, prefix, output,
                                        identity, command_runner(
                                            position + 1, local_records[position]))
                outcome["status"] = "passed"
                outcome[{"base": "base_image", "services": "service_image",
                         "at24c02": "eeprom_image", "selected": "selected_image"}[kind]] = image
            except ConsumerCancelled as error:
                outcome["error"] = str(error)
            except Exception as error:
                outcome["status"] = "failed"
                outcome["failure"] = remember_failure(position + 1, error)
            return outcome

        executor = concurrent.futures.ThreadPoolExecutor(max_workers=workers)
        started = {}
        pending = set()
        next_position = 0
        interrupted = False
        previous_handlers = {}

        def interrupt(signum, frame):
            nonlocal interrupted
            del signum, frame
            # Raising here could interrupt shutdown itself before its report.
            interrupted = True
            cancel.set()

        # Signals reach only the coordinator; set cancellation before waiting
        # for workers so every started process tree can be withdrawn and joined.
        if threading.current_thread() is threading.main_thread():
            for signum in (signal.SIGINT, signal.SIGTERM):
                previous_handlers[signum] = signal.signal(signum, interrupt)
        try:
            while (next_position < len(plan) and len(pending) < workers and
                   not cancel.is_set()):
                future = executor.submit(work, next_position)
                started[future] = next_position
                pending.add(future)
                next_position += 1
            while pending:
                completed, pending = concurrent.futures.wait(
                    pending, return_when=concurrent.futures.FIRST_COMPLETED)
                for future in completed:
                    results[started[future]] = future.result()
                while (next_position < len(plan) and len(pending) < workers and
                       not cancel.is_set()):
                    future = executor.submit(work, next_position)
                    started[future] = next_position
                    pending.add(future)
                    next_position += 1
        except KeyboardInterrupt:
            interrupted = True
            cancel.set()
        finally:
            # Unexpected coordinator errors must also release running children.
            if pending or failures:
                cancel.set()
            executor.shutdown(wait=True, cancel_futures=True)
            for future, position in started.items():
                if future.cancelled():
                    results[position] = {"consumer_index": position + 1,
                                         "status": "cancelled"}
                else:
                    results[position] = future.result()
            for signum, handler in previous_handlers.items():
                signal.signal(signum, handler)
            for commands in local_records:
                records.extend(commands)
            report["consumers"] = [item if item is not None else {
                "consumer_index": index + 1, "status": "not_started"}
                for index, item in enumerate(results)]
            report["selected_images"] = [item["selected_image"] for item in results
                if item is not None and "selected_image" in item]
            report["eeprom_images"] = [item["eeprom_image"] for item in results
                if item is not None and "eeprom_image" in item]
            report["service_images"] = [item["service_image"] for item in results
                if item is not None and "service_image" in item]
        if interrupted:
            error = ValueError("Consumer verification interrupted")
            error.exit_code = 130
            remember_failure(0, error)
        if failures:
            raise ValueError(failures[0]["error"])
        if len(results) != len(plan) or any(
                item is None or item["status"] != "passed" for item in results):
            raise ValueError("Consumer plan was not completely joined and verified")
        command_runner(0, records)(verify_sdk)
        if (file_identity(sdk / ".nexus-source-sdk.json")["sha256"] != report["manifest"]["sha256"]
                or file_identity(manifest) != report["manifest"]):
            raise ValueError("Installed manifest changed during consumer verification")
        if args.archive and file_identity(report["archive"]["path"]) != report["archive"]:
            raise ValueError("Source archive changed during consumer verification")
        report["status"] = "passed"
    except Exception as error:
        if not failures:
            remember_failure(0, error)
    finally:
        if scratch is not None:
            try:
                scratch.cleanup()
            except OSError as error:
                remember_failure(0, ValueError(f"SDK archive cleanup failed: {error}"))
    if failures:
        report.update(status="failed", failures=failures,
                      first_failure=failures[0], error=failures[0]["error"])
        print(f"Source SDK consumers rejected: {report['error']}",
              file=sys.stderr)
    if (output_prepared and output.is_dir() and
            (output / ".nexus-sdk-consumer-check").is_file()):
        atomic_json(output / "verification.json", report)
    return 0 if report["status"] == "passed" else 1


if __name__ == "__main__":
    raise SystemExit(main())
