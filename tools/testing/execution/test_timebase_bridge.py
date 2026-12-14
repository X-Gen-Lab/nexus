"""Inspect real selected MCU/OS target boundaries using host CMake and Ninja."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
F103 = "assemblies/stm32f1_family/f103rb-freertos-tickless.toml"
F103_PERIODIC = "assemblies/stm32f1_family/f103rb-freertos.toml"
F407 = "kernels/f407_freertos_stop/stop.toml"
F411 = "assemblies/stm32f4_power/f411re-adopt-retained.toml"


# Configure the real resolver, kernel and provider. Only the compiler policy
# is host-only here. Firmware links remain part of the actual ARM contracts.
PROJECT = r"""
cmake_minimum_required(VERSION 3.31)
project(timebase_scope LANGUAGES C ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(NEXUS_BINARY_DIR "${CMAKE_BINARY_DIR}")
include("${NEXUS_SOURCE_DIR}/cmake/Nexus.cmake")
include("${NEXUS_SOURCE_DIR}/cmake/platform/Configure.cmake")
include("${NEXUS_SOURCE_DIR}/cmake/platform/Provider.cmake")
include("${NEXUS_SOURCE_DIR}/integrations/Power.cmake")
nexus_resolve_assembly()
add_library(nexus_build_options INTERFACE)
add_library(Nexus::Config ALIAS nexus_build_options)
add_library(nexus_owned_warnings INTERFACE)
_nexus_add_common_targets()
get_filename_component(directory "${NEXUS_SOC_CMAKE_ENTRY}" DIRECTORY)
if(PARENT_POWER)
    add_library(nexus_stm32f1_power OBJECT sibling.c)
endif()
add_subdirectory("${directory}" provider)
nexus_validate_selected_provider("${NEXUS_SOC_TARGET}")
add_library(nexus_platform STATIC "${NEXUS_CONFIG_DIR}/bindings.c")
add_library(Nexus::Platform ALIAS nexus_platform)
set_target_properties(nexus_platform PROPERTIES
    NEXUS_SOC_FAMILY "${NEXUS_SOC_FAMILY}"
    NEXUS_SOURCE_DIR "${NEXUS_SOURCE_DIR}")
target_link_libraries(nexus_platform PUBLIC "${NEXUS_SOC_TARGET}")
_nexus_bind_power(nexus_platform "${NEXUS_SOC_TARGET}")
add_executable(caller caller.c)
target_link_libraries(caller PRIVATE Nexus::Platform)
if(SELECT_STOP)
    nexus_add_stm32f4_freertos_stop(stop_adapter)
    target_link_libraries(caller PRIVATE stop_adapter)
endif()
"""


class TimebaseBridgeTests(unittest.TestCase):
    def configure(self, assembly, *, parent_power=False):
        with tempfile.TemporaryDirectory(prefix="nexus-timebase-") as name:
            source = Path(name)
            build = source / "build"
            (source / "CMakeLists.txt").write_text(PROJECT, encoding="utf-8")
            (source / "caller.c").write_text("int main(void) { return 0; }\n",
                                             encoding="utf-8")
            if parent_power:
                (source / "sibling.c").write_text("int sibling;\n", encoding="utf-8")
            result = subprocess.run([
                "cmake", "-S", source, "-B", build, "-G", "Ninja",
                "-DPython3_EXECUTABLE=" + sys.executable,
                "-DNEXUS_SOURCE_DIR=" + ROOT.as_posix(),
                "-DNEXUS_ASSEMBLY_FILE=" +
                (ROOT / "tests/integration" / assembly).as_posix(),
                "-DPARENT_POWER=" + ("ON" if parent_power else "OFF"),
                "-DSELECT_STOP=" + ("ON" if assembly == F407 else "OFF"),
            ], capture_output=True, text=True, timeout=90)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            if parent_power or "stm32f1_stop/" in assembly or "stm32f1_standby/" in assembly:
                inputs = subprocess.check_output([
                    "ninja", "-C", build, "-t", "query", "libnexus_platform.a",
                ], text=True, timeout=30).replace("\\", "/")
                if parent_power:
                    self.assertNotIn("sibling.c", inputs)
                else:
                    self.assertIn("CMakeFiles/nexus_stm32f1_power.dir/", inputs)
            return json.loads((build / "compile_commands.json").read_text(
                encoding="utf-8"))

    def test_unselected_power_does_not_adopt_a_parent_object(self):
        commands = self.configure("assemblies/stm32f1_family/f103rb-baremetal.toml",
                                  parent_power=True)
        siblings = [row for row in commands if Path(row["file"]).name == "sibling.c"]
        self.assertEqual(len(siblings), 1)
        self.assertNotIn("STM32F103xB", siblings[0]["command"])

    def test_f103_power_calls_belong_to_platform_composition(self):
        for mode, assembly in (
            ("stop", "assemblies/stm32f1_stop/f103rb-stop.toml"),
            ("standby", "assemblies/stm32f1_standby/f103rb-pa0.toml"),
        ):
            with self.subTest(mode=mode):
                commands = self.configure(assembly)
                owner = [row for row in commands if Path(row["file"]).name == mode + ".c"]
                self.assertEqual(len(owner), 1)
                command = owner[0]["command"].replace("\\", "/")
                self.assertIn("CMakeFiles/nexus_stm32f1_power.dir/", command)
                self.assertIn("/platform/include", command)
                self.assertNotIn("/os/freertos/", command)
                for row in commands:
                    args = row["command"].replace("\\", "/")
                    if "CMakeFiles/nexus_soc_stm32f1.dir/" in args:
                        self.assertNotIn("/" + mode + ".c", args)
                        self.assertNotIn("nexus_bindings.h", Path(row["file"]).read_text())

    def test_only_selected_bridges_receive_kernel_and_port_headers(self):
        for assembly in (F103, F407):
            with self.subTest(assembly=assembly):
                commands = self.configure(assembly)
                owners = []
                ordinary = []
                for item in commands:
                    unit = Path(item["file"])
                    if not unit.is_relative_to(ROOT / "soc") and unit.name != "caller.c":
                        continue
                    command = item["command"].replace("\\", "/")
                    if unit.name in ("timebase_lowpower.c", "freertos_stop.c"):
                        owners.append(unit.name)
                        if unit.name == "timebase_lowpower.c":
                            self.assertIn("/platform/include", command)
                        self.assertIn("/os/freertos/private/ports", command)
                        self.assertIn("/ext/freertos/include", command)
                        self.assertNotIn("/os/freertos/private",
                                         command.replace("/os/freertos/private/ports", ""))
                        self.assertNotIn("CMakeFiles/nexus_soc_", command)
                    else:
                        ordinary.append(unit.name)
                        self.assertNotIn("/os/freertos/", command)
                        self.assertNotIn("/ext/freertos/", command)
                expected = ["timebase_lowpower.c"]
                if assembly == F407:
                    expected.append("freertos_stop.c")
                self.assertCountEqual(owners, expected)
                self.assertIn("caller.c", ordinary)
                self.assertGreater(len(ordinary), 1)
                self.assertFalse(any(Path(row["file"]).name == "systick.c"
                                     for row in commands))

    def test_periodic_freertos_keeps_its_kernel_tick_owner(self):
        commands = self.configure(F103_PERIODIC)
        files = [Path(row["file"]) for row in commands]
        self.assertEqual(files.count(ROOT / "os/freertos/systick.c"), 1)
        self.assertNotIn("timebase_lowpower.c", {path.name for path in files})

    def test_baremetal_has_no_kernel_or_lowpower_owners(self):
        commands = self.configure(F411)
        self.assertTrue(any(Path(row["file"]).name == "caller.c"
                            for row in commands))
        for item in commands:
            command = item["command"].replace("\\", "/")
            self.assertNotIn("/freertos/", command)
            self.assertNotIn("timebase_lowpower.c", command)

    def test_rejects_missing_or_invalid_owner_before_link(self):
        cases = (
            ("set(power first second)", "exactly one power owner"),
            ("set(power imported)", "local power object"),
            ("set(power first)", "baremetal power"),
            ("", "exactly one timebase owner"),
            ("set(owners first second)", "exactly one timebase owner"),
            ("set(owners missing)", "local timebase object"),
            ("set(owners provider)", "local timebase object"),
            ("set(owners imported)", "local timebase object"),
            ("set(owners first)\nset(NEXUS_BACKEND baremetal)", "FreeRTOS timebase port"),
            ("set(owners first)\nset(NEXUS_OS_TIMEBASE_LOWPOWER OFF)",
             "unexpected timebase owner"),
        )
        for setup, diagnostic in cases:
            with self.subTest(setup=setup), tempfile.TemporaryDirectory() as name:
                root = Path(name)
                (root / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.31)
project(invalid_owner NONE)
include("{ROOT.as_posix()}/integrations/Power.cmake")
add_library(provider INTERFACE)
add_library(nexus_freertos_timebase_port INTERFACE)
add_library(imported OBJECT IMPORTED)
add_library(first OBJECT)
add_library(second OBJECT)
add_library(platform STATIC)
set(NEXUS_OS_TIMEBASE_LOWPOWER ON)
set(NEXUS_BACKEND freertos)
{setup}
set_property(TARGET provider PROPERTY NEXUS_POWER_BINDING "${{power}}")
set_property(TARGET provider PROPERTY NEXUS_TIMEBASE_BINDING "${{owners}}")
_nexus_bind_power(platform provider)
""", encoding="utf-8")
                result = subprocess.run([
                    "cmake", "-G", "Ninja", "-S", root, "-B", root / "build",
                ], capture_output=True, text=True, timeout=30)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(diagnostic, result.stdout + result.stderr)
