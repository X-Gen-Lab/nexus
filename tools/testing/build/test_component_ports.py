"""Build independent parent consumers and inspect their actual I/O inputs."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]

PROJECT_BASE = """\
cmake_minimum_required(VERSION 3.31)
project(component_ports LANGUAGES C CXX ASM)
set(NEXUS_TEST_SUPPORT ON CACHE BOOL "")
set(NEXUS_BUILD_TESTS OFF CACHE BOOL "")
set(NEXUS_BUILD_WORKLOAD OFF CACHE BOOL "")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_SOURCE_DIR}/assembly.toml")
include("${Nexus_SOURCE_DIR}/cmake/platform/TargetPolicy.cmake")
"""

PROJECT = PROJECT_BASE + """\
function(consumer name component)
    foreach(ext IN ITEMS c cpp)
        set(target "${name}_${ext}")
        add_executable(${target} "${name}.${ext}")
        target_link_libraries(${target} PRIVATE Nexus::${component})
        set_target_properties(${target} PROPERTIES
            CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
        nexus_apply_target_policy(${target})
        nexus_target_warnings(${target} STRICT)
    endforeach()
endfunction()

consumer(health Health)
consumer(sensor LSM6DSOX)
consumer(i2c LSM6DSOXI2C)
consumer(spi LSM6DSOXSPI)
"""

PRIVATE_HEADERS = """\
#if __has_include("lsm6dsox_reg.h") || __has_include("nexus/arch/arch.h")
#error Private headers leaked into the parent
#endif
"""

HEALTH = """\
#include "nexus/components/health.h"
#include "nexus/components/health_resources.h"

int main(void) {
    static nx_progress_t progress;
    static nx_diagnostic_ring_t ring;
    static nx_diagnostic_event_t event;
    nx_health_resources_t resources;
    const uint8_t stack[] = {42U, 42U, 0U};
    return nx_progress_record(&progress, 7U) != NX_SUCCESS ||
           nx_progress_record(&progress, 6U) != NX_ERROR_STATE ||
           nx_diagnostic_ring_init(&ring, &event, 1U) != NX_SUCCESS ||
           nx_health_stack_resources(stack, sizeof(stack), 42U, &ring,
                                     &resources) != NX_SUCCESS ||
           resources.known != (NX_HEALTH_STACK_KNOWN | NX_HEALTH_RING_KNOWN);
}
"""

SENSOR = """\
#include "nexus/components/lsm6dsox.h"

int main(void) {
    static nx_lsm6dsox_t device;
    static nx_lsm6dsox_transport_port_t unbound;
    const nx_lsm6dsox_config_t config = {1U, 2U, NX_LSM6DSOX_DIRECT};
    return nx_lsm6dsox_init(&device, unbound, &config, 100U) != NX_ERROR_INVALID;
}
"""

I2C = """\
#include "nexus/components/lsm6dsox_i2c.h"

static nx_result_t transfer(void* context, nx_i2c_message_t* m, size_t count,
                            nx_time_us_t deadline, size_t* moved) {
    if (count != 2U || m[0].read || !m[1].read || m[0].length != 1U ||
        m[1].length != 1U || m[0].buffer.tx[0] != 0x0fU || deadline != 100U) {
        return NX_ERROR_IO;
    }
    m[1].buffer.rx[0] = *(const uint8_t*)context;
    *moved = 2U;
    return NX_SUCCESS;
}
static const nx_i2c_endpoint_ops_t ops = {transfer, NULL, NULL, NULL};
"""

SPI = """\
#include "nexus/components/lsm6dsox_spi.h"

static nx_result_t transfer(void* context, const uint8_t* tx, uint8_t* rx,
                            size_t bytes, nx_time_us_t deadline, size_t* moved) {
    if (bytes != 2U || tx[0] != 0x8fU || rx == NULL || deadline != 100U) {
        return NX_ERROR_IO;
    }
    rx[1] = *(const uint8_t*)context;
    *moved = 2U;
    return NX_SUCCESS;
}
static const nx_spi_endpoint_ops_t ops = {transfer, NULL, NULL, NULL, NULL};
"""

ADAPTER = """
static nx_time_us_t now(void* context) {
    (void)context;
    return 1U;
}

int main(void) {
    static nx_lsm6dsox_t device;
    uint8_t id = 0U;
    const nx_BUS_endpoint_t endpoint = {&ops, &id};
    const nx_clock_t clock = {now, NULL};
    const nx_lsm6dsox_config_t config = {1U, 2U, NX_LSM6DSOX_DIRECT};
    const nx_lsm6dsox_transport_port_t port =
        nx_lsm6dsox_BUS_transport(&endpoint, clock);
    if (nx_lsm6dsox_init(&device, port, &config, 100U) != NX_ERROR_UNSUPPORTED) {
        return 1;
    }
    id = 0x6cU;
    return nx_lsm6dsox_init(&device, port, &config, 100U) != NX_SUCCESS;
}
"""


class ComponentPorts(unittest.TestCase):
    def command(self, *args):
        result = subprocess.run(
            args, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            timeout=120, check=False, text=True)
        self.assertEqual(result.returncode, 0, result.stdout)
        return result.stdout

    def inputs(self, build, target, domain):
        inputs = self.command("ninja", "-C", build, "-t", "inputs", "-E", target)
        sources = ((build / line).resolve() for line in inputs.splitlines()
                   if line.endswith(".c"))
        return {path.relative_to(ROOT / domain) for path in sources
                if path.is_relative_to(ROOT / domain)}

    def test_freertos_diagnostics_link_the_production_health_adapter(self):
        assembly = ROOT / "tools/configure/assemblies/qiming-freertos-gpio.toml"
        with tempfile.TemporaryDirectory(prefix="health consumer ") as tmp:
            parent = Path(tmp)
            (parent / "CMakeLists.txt").write_text("""\
cmake_minimum_required(VERSION 3.31)
project(consumer C ASM)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${CMAKE_CURRENT_SOURCE_DIR}/assembly.toml")
if(DIAGNOSTIC)
    nexus_add_firmware(observe SOURCES main.c LIBRARIES Nexus::HealthFreeRTOS)
    nexus_target_warnings(observe STRICT)
elseif(TARGET Nexus::HealthFreeRTOS)
    message(FATAL_ERROR "Unselected FreeRTOS diagnostics")
endif()
""", encoding="utf-8")
            (parent / "main.c").write_text("""\
#include "nexus/components/health_freertos.h"
#include <stddef.h>

int main(void) {
    nx_health_resources_t sample = {0};
    return nx_health_freertos_resources(NULL, NULL, &sample) != NX_SUCCESS;
}
""", encoding="utf-8")
            for profile in ("minimal", "diagnostic"):
                build = parent / profile
                (parent / "assembly.toml").write_text(
                    assembly.read_text(encoding="utf-8") + f'\n[os]\nprofile = "{profile}"\n',
                    encoding="utf-8")
                self.command("cmake", "-S", parent, "-B", build, "-G", "Ninja",
                             f"-DNexus_DIR={ROOT / 'cmake'}",
                             f"-DPython3_EXECUTABLE={sys.executable}",
                             f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'cmake/toolchains/arm-gcc.cmake'}",
                             "-DCMAKE_BUILD_TYPE=Release",
                             "-DDIAGNOSTIC=" + ("ON" if profile == "diagnostic" else "OFF"))
                if profile == "diagnostic":
                    self.command("cmake", "--build", build,
                                 "--target", "observe", "--parallel", "2")
                    self.assertIn(Path("services/health/src/health_freertos.c"),
                                  self.inputs(build, "observe", "components"))

    def test_component_archives_resolve_with_only_their_declared_ports(self):
        # Force the linker to visit every object, including uncalled failure paths.
        # The application supplies its monotonic clock, never a hardware provider.
        profiles = {
            (): ("MotorControl", "AxisControl", "CurrentControl", "ModulationControl",
                 "DriveControl", "Debounce", "Timers", "FSM", "EventFanout", "AMPIPC",
                 "Framing", "ATClient", "WallClock", "ModbusTCP", "XModem", "Log"),
            ("time",): ("BMP280", "Periodic", "USBRole"),
            ("request",): ("I3CController",),
            ("request", "time"): ("BusOwner", "OwnerObserver", "MappedStorage"),
        }
        with tempfile.TemporaryDirectory(prefix="nexus standalone ") as tmp:
            parent = Path(tmp)
            build = parent / "build"
            assembly = ROOT / "tests/support/native/assemblies/native-empty.toml"
            (parent / "assembly.toml").write_bytes(assembly.read_bytes())
            (parent / "consumer.c").write_text(
                '#include "nexus/core/time.h"\n'
                'nx_time_us_t nx_time_now_us(void) { return 1; }\n'
                'int main(void) { return 0; }\n')
            project = PROJECT_BASE
            targets = {}
            for units, ports in profiles.items():
                for port in ports:
                    name = f"consume_{port}"
                    targets[name] = units
                    project += (f"add_executable({name} consumer.c)\n"
                                f"target_link_libraries({name} PRIVATE "
                                f'"$<LINK_LIBRARY:WHOLE_ARCHIVE,Nexus::{port}>")\n')
            (parent / "CMakeLists.txt").write_text(project, encoding="utf-8")
            self.command("cmake", "-S", parent, "-B", build, "-G", "Ninja",
                         f"-DNexus_DIR={ROOT / 'cmake'}",
                         f"-DPython3_EXECUTABLE={sys.executable}")
            self.command("cmake", "--build", build, "--parallel", "2",
                         "--target", *targets)
            for target, units in targets.items():
                with self.subTest(target=target):
                    self.command(build / target)
                    self.assertFalse(self.inputs(build, target, "io"))
                    self.assertEqual(self.inputs(build, target, "core"),
                                     {Path("src") / f"{unit}.c" for unit in units})

    def test_independent_c_and_cpp_consumers(self):
        sources = {"health": HEALTH, "sensor": SENSOR,
                   "i2c": I2C + ADAPTER.replace("BUS", "i2c"),
                   "spi": SPI + ADAPTER.replace("BUS", "spi")}
        with tempfile.TemporaryDirectory(prefix="nexus ports ") as tmp:
            parent = Path(tmp)
            build = parent / "build"
            assembly = ROOT / "tests/support/native/assemblies/native-empty.toml"
            (parent / "assembly.toml").write_text(
                'components = ["lsm6dsox"]\n'
                + assembly.read_text(encoding="utf-8"),
                encoding="utf-8")
            (parent / "CMakeLists.txt").write_text(PROJECT, encoding="utf-8")
            targets = {}
            for name, source in sources.items():
                for ext in ("c", "cpp"):
                    (parent / f"{name}.{ext}").write_text(
                        PRIVATE_HEADERS + source, encoding="utf-8")
                    targets[f"{name}_{ext}"] = name
            self.command("cmake", "-S", parent, "-B", build, "-G", "Ninja",
                         f"-DNexus_DIR={ROOT / 'cmake'}",
                         f"-DPython3_EXECUTABLE={sys.executable}")
            self.command("cmake", "--build", build, "--parallel", "2",
                         "--target", *targets)
            for target, name in targets.items():
                with self.subTest(target=target):
                    self.command(build / target)
                    expected = set()
                    if name in ("i2c", "spi"):
                        expected = self.inputs(build, f"nexus_io_{name}", "io")
                        self.assertTrue(expected)
                    self.assertEqual(self.inputs(build, target, "io"), expected)
                    core = {"health": {"stack_observation"}, "sensor": set(),
                            "i2c": {"request"}, "spi": {"request", "time"}}
                    self.assertEqual(self.inputs(build, target, "core"),
                                     {Path("src") / f"{unit}.c" for unit in core[name]})
