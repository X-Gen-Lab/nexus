"""Build standalone Core clients and inspect their real Ninja input closures."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]


class CorePortTests(unittest.TestCase):
    def build_clients(self, clients, *, standalone_control=False):
        with tempfile.TemporaryDirectory(prefix="nexus core ports ") as directory:
            source = Path(directory)
            build = source / "build"
            rules = [f'''cmake_minimum_required(VERSION 3.31)
project(core_ports LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
enable_testing()
''']
            if standalone_control:
                rules.append(f'add_subdirectory("{ROOT.as_posix()}/components/control" '
                             'control EXCLUDE_FROM_ALL)')
            else:
                rules.append(f'''
set(NEXUS_SOURCE_DIR "{ROOT.as_posix()}")
set(NEXUS_CPU_ARCH native)
set(NEXUS_ENUM_ABI native-int)
set(NEXUS_CPU_COMPILE_OPTIONS "")
set(NEXUS_OPTIMIZATION O0)
set(NEXUS_SOC_FAMILY native)
include("{ROOT.as_posix()}/cmake/platform/Options.cmake")
add_subdirectory("{ROOT.as_posix()}/core" core EXCLUDE_FROM_ALL)
if(TARGET Nexus::PlatformLifecycle)
    message(FATAL_ERROR "Core must not construct the platform coordinator")
endif()
add_subdirectory("{ROOT.as_posix()}/arch" arch EXCLUDE_FROM_ALL)
add_subdirectory("{ROOT.as_posix()}/io" io EXCLUDE_FROM_ALL)
add_subdirectory("{ROOT.as_posix()}/components/algorithms" algorithms EXCLUDE_FROM_ALL)
add_subdirectory("{ROOT.as_posix()}/components/protocols/xmodem" xmodem EXCLUDE_FROM_ALL)
''')
            checks = {}
            for port, (header, body, units) in clients.items():
                for suffix in ("c", "cpp"):
                    name = f"consume_{port}_{suffix}"
                    (source / f"{name}.{suffix}").write_text(
                        f'#include "nexus/{header}.h"\nint main(void) {{ {body} }}\n')
                    rules.extend((f"add_executable({name} {name}.{suffix})",
                                  f"target_link_libraries({name} PRIVATE Nexus::{port})",
                                  f"add_test(NAME {name} COMMAND {name})"))
                    checks[name] = (port, units)
            (source / "CMakeLists.txt").write_text("\n".join(rules) + "\n")
            environment = {k: v for k, v in os.environ.items()
                           if not k.startswith("CMAKE_")}

            def run(*args):
                result = subprocess.run(args, cwd=source, env=environment,
                                        text=True, capture_output=True, timeout=120)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                return result.stdout

            run("cmake", "-S", ".", "-B", "build", "-G", "Ninja")
            run("cmake", "--build", "build", "--parallel", "2")
            run("ctest", "--test-dir", "build", "--output-on-failure", "--no-tests=error")
            for name, (port, units) in checks.items():
                with self.subTest(client=name):
                    inputs = run("ninja", "-C", "build", "-t", "inputs", "-E", name)
                    paths = {(build / line).resolve() for line in inputs.splitlines()
                             if line.endswith((".c", ".cpp", ".S"))}
                    self.assertIn((source / name).with_suffix("." + name.rsplit("_", 1)[1]),
                                  paths)
                    owned = {p.relative_to(ROOT) for p in paths if p.is_relative_to(ROOT)}
                    if standalone_control:
                        self.assertEqual(owned, {Path("components") / (s + ".c")
                                                 for s in units})
                    elif port.startswith("Algorithms") or port == "XModem":
                        scalar = Path("components/algorithms/src")
                        expected = {scalar / f"{unit}.c" for unit in units}
                        if port == "Algorithms":
                            expected = {p.relative_to(ROOT) for p in (ROOT / scalar).glob("*.c")}
                        if port == "XModem":
                            expected.add(Path("components/protocols/xmodem/src/xmodem.c"))
                        self.assertEqual(owned, expected)
                        if port in ("AlgorithmsCRC", "AlgorithmsEndian", "XModem"):
                            commands = run("ninja", "-C", "build", "-t", "commands", name)
                            self.assertNotIn("-lm", commands.split())
                    elif port == "IOGPIO":
                        self.assertEqual(owned, {Path("io/src/api/gpio.c"),
                                                 Path("io/src/api/pin_state.c")})
                    else:
                        self.assertEqual(owned, {Path("core/src") / f"{unit}.c"
                                                 for unit in units})

    def test_control_reuses_motion_only_from_the_same_source_tree(self):
        with tempfile.TemporaryDirectory(prefix="control sources ") as tmp:
            parent = Path(tmp)
            other = parent / "other/components/algorithms"
            algorithms = ROOT / "components/algorithms"
            shutil.copytree(algorithms, other)
            for name, path in (("same", algorithms), ("mixed", other)):
                with self.subTest(source=name):
                    (parent / "CMakeLists.txt").write_text(
                        "cmake_minimum_required(VERSION 3.31)\nproject(pair LANGUAGES C)\n"
                        f'add_subdirectory("{path.as_posix()}" algorithms EXCLUDE_FROM_ALL)\n'
                        f'add_subdirectory("{ROOT.as_posix()}/components/control" control '
                        'EXCLUDE_FROM_ALL)\n')
                    result = subprocess.run(
                        ["cmake", "-S", ".", "-B", name, "-G", "Ninja"], cwd=parent,
                        text=True, capture_output=True, timeout=120)
                    if name == "same":
                        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    else:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn("same Nexus source", result.stderr)

    def test_control_rejects_installed_sources_missing_the_manifest(self):
        with tempfile.TemporaryDirectory(prefix="control SDK ") as tmp:
            prefix = Path(tmp)
            loader = prefix / "lib/cmake/Nexus/NexusConfig.cmake"
            loader.parent.mkdir(parents=True)
            loader.touch()
            components = prefix / "share/nexus/src/components"
            for name in ("algorithms", "control"):
                shutil.copytree(ROOT / "components" / name, components / name)
            (prefix / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.31)\nproject(leaf LANGUAGES C)\n"
                "add_subdirectory(share/nexus/src/components/control EXCLUDE_FROM_ALL)\n")
            result = subprocess.run(
                ["cmake", "-S", ".", "-B", "build", "-G", "Ninja"], cwd=prefix,
                text=True, capture_output=True, timeout=120)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("Missing expected Nexus source SDK manifest", result.stderr)

    def test_standalone_control_clients_need_only_the_selected_kernels(self):
        motor = "control/motor/src/motor"
        common = "control/modulation/src/modulation"
        phase = "control/modulation/src/phase_shunt"
        bus = "control/modulation/src/single_shunt"
        voltage = "nx_motor_ab_t v = {0, 0}; nx_modulation_output_t out; "
        self.build_clients({
            "CurrentControl": ("control/current",
                               "return nx_current_calibration_check(NULL) != NX_ERROR_INVALID;",
                               {"control/current/src/current"}),
            "MotorControl": ("control/motor",
                             "const float abc[3] = {1, -0.5f, -0.5f}; nx_motor_ab_t ab; "
                             "return nx_motor_clarke(abc, &ab) != NX_SUCCESS || "
                             "ab.alpha != 1 || ab.beta != 0;", {motor}),
            "AxisControl": ("control/axis",
                            "return nx_axis_initialize(NULL, NULL, NULL) != NX_ERROR_INVALID;",
                            {"control/axis/src/axis", "algorithms/src/motion"}),
            "DriveControl": ("control/drive",
                             "nx_drive_references_t q; nx_drive_reference_t slots[2]; "
                             "return nx_drive_references_initialize(&q, slots, 2, 1, 1) "
                             "!= NX_SUCCESS;", {motor, "control/drive/src/drive"}),
            "ModulationControl": ("control/modulation",
                                  voltage + "return nx_modulation_plan(NULL, v, 24, &out) "
                                  "!= NX_ERROR_INVALID;",
                                  {common, phase, bus, "control/modulation/src/dispatch"}),
            "ModulationPhase": ("control/modulation",
                                voltage + "return nx_modulation_phase_plan(NULL, v, 24, &out) "
                                "!= NX_ERROR_INVALID;", {common, phase}),
            "ModulationBus": ("control/modulation",
                              voltage + "return nx_modulation_bus_plan(NULL, v, 24, &out) "
                              "!= NX_ERROR_INVALID;", {common, bus}),
        }, standalone_control=True)

    def test_scalar_and_gpio_do_not_pull_in_core_engines_or_arch(self):
        self.build_clients({
            "Algorithms": ("algorithms/numeric",
                           "return nx_saturate_i16(32768) != 32767;", set()),
            "IOGPIO": ("io/gpio",
                       "return nx_gpio_signal_write(NULL, false) != NX_ERROR_INVALID;", set()),
        })

    def test_xmodem_needs_only_crc(self):
        self.build_clients({
            "XModem": ("components/xmodem",
                       "return nx_xmodem_poll(NULL, 0) != NX_ERROR_INVALID;", {"crc"}),
        })

    def test_independent_algorithms_link_only_their_implementations(self):
        self.build_clients({
            "AlgorithmsCRC": ("algorithms/crc",
                              "uint32_t state = 0; return nx_crc_update(&nx_crc8_smbus, "
                              "\"123456789\", 9, &state) != NX_SUCCESS || state != 244;", {"crc"}),
            "AlgorithmsEndian": ("algorithms/endian",
                                 "uint64_t x; return nx_endian_read(\"AB\", 2, false, &x) "
                                 "!= NX_SUCCESS || x != 0x4142;", {"endian"}),
            "AlgorithmsPID": ("algorithms/pid",
                              "return nx_pid_initialize(NULL, NULL) != NX_ERROR_INVALID;",
                              {"pid", "control"}),
        })

    def test_core_ports_select_only_owned_implementations(self):
        self.build_clients({
            "CoreTypes": ("core/status", "return NX_SUCCESS != 0;", set()),
            "CoreTime": ("core/time", "return nx_deadline_after(3, 4) != 7;", {"time"}),
            "StackObservation": ("core/stack_observation",
                                 "return nx_stack_observe(NULL, 0, 0, NULL) "
                                 "!= NX_ERROR_INVALID;", {"stack_observation"}),
            "CoreFault": ("core/fault",
                          "nx_fault_observe(NX_FAULT_PLATFORM, NX_ERROR_IO, __FILE__, "
                          "__LINE__); return 0;", {"fault"}),
            "Silicon": ("core/silicon", "return nx_silicon_preflight(NULL, NULL, NULL) "
                        "!= NX_ERROR_INVALID;", {"silicon"}),
            "CoreRequest": ("core/request", "nx_request_t r; nx_request_initialize(&r); "
                            "return nx_request_state(&r) != NX_REQUEST_READY;", {"request"}),
            "RequestObserver": ("core/request_observer",
                                "nx_request_observer_t o = {0}; nx_request_observer_detach(&o); "
                                "return 0;", {"request", "request_observer"}),
            "Lifecycle": ("core/lifecycle",
                          "return nx_lifecycle_stop(NULL, NULL) != NX_ERROR_INVALID;",
                          {"lifecycle"}),
        })
