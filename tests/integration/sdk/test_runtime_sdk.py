"""Build real CPU-only Runtime consumers and reject stale or incomplete SDKs."""

import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[3]
COMMANDS = []

APPLICATION = """#include "nexus/arch/arch.h"
#include "nexus/arch/atomic.h"
#include "nexus/core/request.h"
#include "nexus/io/gpio.h"
#include "nexus/os/baremetal.h"
#include "nexus_config.h"
#include <stdio.h>

#ifndef NEXUS_PLATFORM_VERSION
#error "Missing generated source interface version"
#endif
#if NEXUS_FACTORY_ABI_EPOCH != 7U
#error "Unsupported generated factory interface epoch"
#endif

nx_time_us_t nx_time_now_us(void) {
    return 42;
}

static uint64_t notification_clock(void* context) {
    (void)context;
    return nx_time_now_us();
}

int main(void) {
    nx_request_t request;
    nx_request_initialize(&request);
    if (nx_request_prepare(&request, nx_deadline_after(42, 100)) != NX_SUCCESS
        || nx_request_admit(&request, NX_REQUEST_ACTIVE) != NX_SUCCESS) {
        return 1;
    }
    nx_request_settle(&request, NX_SUCCESS, 3);
    nx_result_t result = NX_ERROR_STATE;
    size_t transferred = 0;
    if (nx_request_result(&request, &result, &transferred) != NX_SUCCESS
        || result != NX_SUCCESS || transferred != 3) {
        return 2;
    }
    nx_baremetal_notify_t notification;
    if (nx_baremetal_notify_init(&notification, notification_clock, NULL)
        != NX_SUCCESS) {
        return 3;
    }
    nx_wait_port_t port = nx_baremetal_notify_port(&notification);
    uint32_t sequence = port.arm(port.context);
    if (port.wait(port.context, sequence, 100) != NX_ERROR_BUSY
        || port.wake(port.context) != NX_SUCCESS
        || port.wait(port.context, sequence, 100) != NX_SUCCESS) {
        return 4;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    bool masked = nx_arch_irq_masks().primask == 1;
    nx_arch_irq_restore(saved);
    if (!masked || nx_arch_irq_masks().primask != 0
        || nx_arch_exception_number() != 0 || !nx_arch_is_privileged()
        || nx_gpio_port_write(NULL, 1, 0) != NX_ERROR_INVALID) {
        return 5;
    }
    uint32_t word = 7;
    uint32_t expected = 7;
    if (!nx_atomic_u32_compare_exchange_acq_rel(&word, &expected, 9)
        || nx_atomic_u32_load_acquire(&word) != 9) {
        return 6;
    }
    printf("%u\\n", (unsigned)NEXUS_CORE_HZ);
    return 0;
}
"""


def run_process(arguments):
    """Retain real commands when the development evidence path is supplied."""
    environment = os.environ.copy()
    for key in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH",
                "OBJC_INCLUDE_PATH", "CMAKE_INCLUDE_PATH",
                "CMAKE_LIBRARY_PATH", "LIBRARY_PATH"):
        environment.pop(key, None)
    tools = ROOT / (".venv/Scripts" if os.name == "nt" else ".venv/bin")
    environment["PATH"] = str(tools) + os.pathsep + environment["PATH"]
    command = [str(argument) for argument in arguments]
    started = time.monotonic()
    result = subprocess.run(command, env=environment, text=True,
                            capture_output=True, timeout=180)
    evidence = environment.get("NEXUS_RUNTIME_TEST_EVIDENCE")
    if evidence:
        directory = Path(evidence)
        directory.mkdir(parents=True, exist_ok=True)
        index = len(COMMANDS)
        (directory / f"{index:03d}.stdout.txt").write_text(result.stdout)
        (directory / f"{index:03d}.stderr.txt").write_text(result.stderr)
        COMMANDS.append({"command": command, "return_code": result.returncode,
                         "seconds": time.monotonic() - started})
        (directory / "commands.json").write_text(
            json.dumps(COMMANDS, indent=2) + "\n")
    return result


def run_ok(arguments):
    result = run_process(arguments)
    if result.returncode:
        raise AssertionError(result.stdout + result.stderr)
    return result


def native_facts():
    soc = json.loads((ROOT / "tests/support/native/soc.json").read_text())
    return {"schema_version": 1, "cpu": soc["cpu"], "irq": soc["irq"],
            "clock_hz": soc["clock_profiles"]["model"]["core_hz"]}


def prepare_consumer(directory, entry, call=None, *, languages="C CXX"):
    """Author only CPU facts and Runtime choices, with no Board or instances."""
    source = directory / "consumer source"
    build = directory / "consumer build"
    source.mkdir(parents=True)
    (source / "cpu.json").write_text(json.dumps(native_facts()) + "\n")
    (source / "runtime.toml").write_text(
        'schema_version = 1\ncpu_facts = "cpu.json"\n'
        'backend = "baremetal"\noptimization = "O2"\n')
    if call is None:
        call = 'nexus_add_runtime(ASSEMBLY "runtime.toml")\n'
    (source / "CMakeLists.txt").write_text(
        "cmake_minimum_required(VERSION 3.31)\n"
        f"project(runtime_consumer LANGUAGES {languages})\n"
        "set(CMAKE_C_STANDARD 11)\nset(CMAKE_C_STANDARD_REQUIRED ON)\n"
        "set(CMAKE_C_EXTENSIONS OFF)\nset(CMAKE_CXX_STANDARD 17)\n"
        "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n"
        "set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n"
        'set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")\n'
        + entry + call
        + "foreach(forbidden Nexus::Platform Nexus::Factory Nexus::Board "
          "Nexus::NativeModel Nexus::OSNative)\n"
          "    if(TARGET ${forbidden})\n"
          '        message(FATAL_ERROR "Unexpected platform ${forbidden}")\n'
          "    endif()\nendforeach()\n"
          "get_target_property(bundle Nexus::Runtime NEXUS_CONFIG_DIR)\n"
          'file(WRITE "${CMAKE_BINARY_DIR}/runtime-config-dir.txt" "${bundle}")\n'
          "foreach(language c cpp)\n"
          "    add_executable(app_${language} main.${language})\n"
          "    nexus_apply_firmware_policy(app_${language})\n"
          "    target_link_libraries(app_${language} PRIVATE Nexus::Runtime "
          "Nexus::CoreRequest Nexus::CoreTime Nexus::IOGPIO)\n"
          "endforeach()\n")
    for extension in ("c", "cpp"):
        (source / f"main.{extension}").write_text(APPLICATION)
    return source, build


class RuntimeConsumerAssertions:
    def assert_crc_consumer(self, source, root, *arguments):
        """Use only the scalar directory in a C application with its own ABI."""
        source.mkdir(parents=True)
        build = source / "build"
        (source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\n'
            'project(crc_check LANGUAGES C)\n'
            'add_subdirectory("${NEXUS_SOURCE}/components/algorithms" nx-algorithms)\n'
            'if(TARGET Nexus::Config OR TARGET Nexus::Runtime OR TARGET Nexus::Platform)\n'
            '    message(FATAL_ERROR "Unexpected runtime or platform")\n'
            'endif()\n'
            'add_executable(crc_check main.c)\n'
            'target_link_libraries(crc_check PRIVATE Nexus::AlgorithmsCRC)\n')
        (source / "main.c").write_text(
            '#include "nexus/algorithms/crc.h"\n\n'
            'int main(void) {\n'
            '    const nx_crc_model_t* model = &nx_crc32_iso_hdlc;\n'
            '    uint32_t state = model->initial;\n'
            '    uint32_t result = 0;\n'
            '    return nx_crc_update(model, "123456789", 9, &state) != NX_SUCCESS ||\n'
            '           nx_crc_finish(model, state, &result) != NX_SUCCESS ||\n'
            '           result != UINT32_C(0xCBF43926);\n'
            '}\n')
        self.assert_configures(source, build, f"-DNEXUS_SOURCE={root}", *arguments)
        run_ok(["cmake", "--build", build, "--parallel", "2"])
        run_ok([build / ("crc_check.exe" if os.name == "nt" else "crc_check")])
        deps = run_ok(["ninja", "-C", build, "-t", "deps"]).stdout
        files = {(build / line.strip()).resolve() for line in deps.splitlines()
                 if line.startswith(" ")}
        self.assertEqual({path for path in files if path.is_relative_to(root)}, {
            root / "core/include/nexus/core/status.h",
            root / "components/algorithms/include/nexus/algorithms/crc.h",
            root / "components/algorithms/src/crc.c",
        })
        commands = run_ok(["ninja", "-C", build, "-t", "commands", "crc_check"])
        self.assertNotIn("-lm", commands.stdout.split())
        return build

    def configure(self, source, build, *arguments):
        return run_process(["cmake", "-S", source, "-B", build,
                            "-G", "Ninja", *arguments])

    def assert_configures(self, source, build, *arguments):
        result = self.configure(source, build, *arguments)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result

    def assert_builds_and_runs(self, build, clock_hz=1000000):
        run_ok(["cmake", "--build", build, "--parallel", "2"])
        for name in ("app_c", "app_cpp"):
            executable = name + (".exe" if os.name == "nt" else "")
            result = run_ok([build / "bin" / executable])
            self.assertEqual(result.stdout.strip(), str(clock_hz))

    def assert_public_graph(self, build, original_source=None):
        commands = json.loads((build / "compile_commands.json").read_text())
        self.assertGreater(len(commands), 4)
        names = {Path(command["file"]).name for command in commands}
        self.assertLessEqual({"request.c", "nx_arch_native.c", "gpio.c",
                              "notify.c", "main.c", "main.cpp"}, names)
        # A generated rule for an optional target is not a compiled object.
        objects = {path.name for path in build.rglob("nx_arch_*.c.*")
                   if path.suffix in {".o", ".obj"}}
        self.assertEqual({name.rsplit(".", 1)[0] for name in objects},
                         {"nx_arch_native.c", "nx_arch_features.c", "nx_arch_sleep.c"})
        for command in commands:
            arguments = command.get("command", "")
            self.assertNotIn("/vendors/", arguments)
            self.assertNotIn("/soc/", arguments)
            self.assertNotIn("/tests/support/native/drivers/", arguments)
            self.assertNotIn("/os/native/", arguments)
            self.assertNotIn("googletest", arguments)
            self.assertNotIn("googlemock", arguments)
            if original_source is not None:
                self.assertNotIn(str(original_source) + "/", arguments)


class RuntimeCMakeTests(RuntimeConsumerAssertions, unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="nexus CPU runtime ")
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.entry = (
            f'find_package(Nexus CONFIG REQUIRED PATHS "{ROOT}/cmake" '
            'NO_DEFAULT_PATH)\n')

    def consumer(self, call=None):
        return prepare_consumer(self.directory, self.entry, call)

    def test_checkout_crc_builds_without_python_or_assembly(self):
        self.assert_crc_consumer(self.directory / "crc", ROOT,
                                 "-DCMAKE_DISABLE_FIND_PACKAGE_Python3=TRUE")

    def test_native_c_and_cpp_link_shared_production_targets_and_run(self):
        source, build = self.consumer()
        self.assert_configures(source, build)
        self.assert_builds_and_runs(build)
        self.assert_public_graph(build)

    def test_enabled_languages_must_agree_on_actual_native_enum_width(self):
        source, build = self.consumer()
        for language in ("C", "CXX"):
            with self.subTest(language=language):
                result = self.configure(source, build / language,
                                        f"-DCMAKE_{language}_FLAGS=-fshort-enums")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(f"ABI probe failed for {language}", result.stderr)

    def test_native_profile_and_selected_algorithm_use_no_platform_or_os(self):
        source, build = self.consumer()
        (source / "numeric.c").write_text(
            '#include "nexus/algorithms/numeric.h"\n'
            'int main(void) { return nx_saturate_i16(32768) != 32767; }\n')
        with (source / "CMakeLists.txt").open("a") as project:
            project.write(
                'add_executable(scalar numeric.c)\n'
                'target_link_libraries(scalar PRIVATE Nexus::AlgorithmsNumeric)\n'
                'get_target_property(profile Nexus::Config NEXUS_BUILD_PROFILE)\n'
                'file(WRITE "${CMAKE_BINARY_DIR}/profile.txt" "${profile}")\n')
        self.assert_configures(source, build)
        run_ok(["cmake", "--build", build, "--target", "scalar", "--parallel", "2"])
        run_ok([build / "bin" / ("scalar.exe" if os.name == "nt" else "scalar")])
        inputs = run_ok(["ninja", "-C", build, "-t", "inputs", "-E", "scalar"]).stdout
        self.assertIn("components/algorithms/src/numeric.c", inputs)
        for layer in ("/os/", "/arch/", "/soc/", "/boards/", "bindings.c"):
            self.assertNotIn(layer, inputs)
        path = Path((build / "profile.txt").read_text())
        self.assertTrue(path.is_file(), path)
        profile = json.loads(path.read_text())
        self.assertEqual(profile["backend"], "application-runtime")
        self.assertEqual(profile["ownership"]["startup"], "application")
        self.assertEqual(profile["ownership"]["layout"], "application")
        self.assertFalse(profile["lto"])
        self.assertIn("-Werror", profile["owned_diagnostics"])
        self.assertEqual(profile["cpu"]["enum_abi"], "native-int")
        self.assertEqual(set(profile["languages"]), {"C", "CXX"})
        result = run_ok([sys.executable, ROOT / "tools/measurement/artifacts.py",
                         "--native", "--build", build, "--profile", path,
                         "--target", "scalar", "--ninja", "ninja"])
        graph = json.loads(result.stdout)
        self.assertIn("nexus_algorithms_numeric", graph["targets"])
        self.assertNotIn("nexus_algorithms", graph["targets"])
        self.assertIn("scalar", graph["link_command"])
        self.assertNotIn("app_cpp", graph["targets"])
        self.assertEqual({unit["language"] for unit in graph["compilations"]}, {"C"})
        self.assertTrue(any(item.endswith("nexus/algorithms/numeric.h")
                            for item in graph["files"]))
        for language in profile["languages"].values():
            self.assertTrue(Path(language["object"]["path"]).is_file())
            self.assertEqual(len(language["compiler"]["sha256"]), 64)

    def test_language_enabled_by_a_later_consumer_is_also_probed(self):
        source, build = prepare_consumer(self.directory, self.entry,
                                         languages="C")
        project = source / "CMakeLists.txt"
        project.write_text(project.read_text().replace(
            'foreach(language c cpp)', 'enable_language(CXX)\nforeach(language c cpp)'))
        result = self.configure(source, build, "-DCMAKE_CXX_FLAGS=-fshort-enums")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("ABI probe failed for CXX", result.stderr)

    def test_adding_a_checked_language_preserves_the_same_assembly(self):
        source, build = self.consumer()
        project = source / "CMakeLists.txt"
        both = project.read_text()
        project.write_text(both.replace("LANGUAGES C CXX", "LANGUAGES C")
                           .replace("foreach(language c cpp)", "foreach(language c)"))
        self.assert_configures(source, build)
        project.write_text(both)
        self.assert_configures(source, build)
        self.assert_builds_and_runs(build)

    def test_one_build_tree_keeps_its_selected_assembly_path(self):
        source, build = self.consumer()
        self.assert_configures(source, build)
        (source / "other.toml").write_bytes((source / "runtime.toml").read_bytes())
        project = source / "CMakeLists.txt"
        project.write_text(project.read_text().replace("runtime.toml", "other.toml"))
        result = self.configure(source, build)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("separate build tree", result.stderr)

    def test_optimized_clock_owner_uses_only_public_runtime_headers(self):
        source, build = self.consumer()
        with (source / "CMakeLists.txt").open("a") as project:
            project.write("foreach(language c cpp)\n"
                          "    add_executable(owner_${language} owner.${language})\n"
                          "    target_link_libraries(owner_${language} PRIVATE "
                          "Nexus::Runtime Nexus::ClockDomain)\n"
                          "endforeach()\n")
        for ext in ("c", "cpp"):
            (source / f"owner.{ext}").write_text(
                '#include "nexus/platform/clock_domain_owner.h"\n'
                '#if __has_include("nexus/platform/clock_domain_guard.h") || '
                '__has_include("nexus/platform/clock_domain_lifecycle.h") || '
                '__has_include("nexus/platform/clock_domain_sleep.h")\n'
                '#error Private clock port exposed to an application\n'
                '#endif\n'
                'static nx_clock_domain_t domain;\n'
                'int main(void) {\n'
                '    if (nx_clock_domain_construct(&domain, 0) != NX_ERROR_INVALID) return 1;\n'
                '    return nx_clock_domain_construct(&domain, 1) != NX_SUCCESS;\n'
                '}\n')
        self.assert_configures(source, build)
        run_ok(["cmake", "--build", build, "--target", "owner_c", "owner_cpp",
                "--parallel", "2"])
        for target in ("owner_c", "owner_cpp"):
            run_ok([build / "bin" / (target + (".exe" if os.name == "nt" else ""))])

    def test_runtime_io_and_engines_are_selected_by_the_consumer(self):
        source, build = self.consumer()
        with (source / "CMakeLists.txt").open("a") as project:
            project.write("add_executable(minimal minimal.c)\n"
                          "target_link_libraries(minimal PRIVATE Nexus::Runtime)\n"
                          "add_executable(observer observer.c)\n"
                          "target_link_libraries(observer PRIVATE Nexus::OwnerObserver)\n"
                          "add_executable(full main.c)\n"
                          "target_link_libraries(full PRIVATE Nexus::Runtime "
                          "Nexus::Core Nexus::IO)\n")
        (source / "minimal.c").write_text(
            '#include "nexus/core/status.h"\n'
            'int main(void) { return NX_SUCCESS != 0; }\n')
        (source / "observer.c").write_text(
            '#include "nexus/components/owner_observer.h"\n'
            'int main(void) { return nx_owner_observer_bind(NULL, NULL) != NX_ERROR_INVALID; }\n')
        self.assert_configures(source, build)
        run_ok(["cmake", "--build", build, "--parallel", "2"])
        for target, selected in (("minimal", set()),
                                 ("observer", {"request.c", "time.c"}),
                                 ("app_c", {"gpio.c", "pin_state.c", "request.c", "time.c"}),
                                 ("app_cpp", {"gpio.c", "pin_state.c", "request.c", "time.c"}),
                                 ("full", None)):
            with self.subTest(target=target):
                executable = target + (".exe" if os.name == "nt" else "")
                run_ok([build / "bin" / executable])
                inputs = run_ok(["ninja", "-C", build, "-t", "inputs", "-E", target])
                if target == "observer":
                    self.assertNotIn("/os/wait.c", inputs.stdout.replace("\\", "/"))
                used = {path.name for line in inputs.stdout.splitlines()
                        if line.endswith(".c") and
                        (path := (build / line).resolve()).is_relative_to(ROOT) and
                        path.relative_to(ROOT).parts[0] in {"core", "io"}}
                if selected is None:
                    self.assertLessEqual({"gpio.c", "spi.c", "uart.c", "lifecycle.c"}, used)
                else:
                    self.assertEqual(used, selected)

    def test_changed_cpu_facts_reconfigure_and_publish_new_identity(self):
        source, build = self.consumer()
        self.assert_configures(source, build)
        self.assert_builds_and_runs(build)
        bundle = Path((build / "runtime-config-dir.txt").read_text())
        before = json.loads((bundle / "resolved-cpu.json").read_text())
        facts = native_facts()
        facts["clock_hz"] = 2000000
        (source / "cpu.json").write_text(json.dumps(facts) + "\n")
        self.assert_builds_and_runs(build, clock_hz=2000000)
        after = json.loads((bundle / "resolved-cpu.json").read_text())
        self.assertEqual(after["clock_hz"], 2000000)
        self.assertNotEqual(before["input_sha256"], after["input_sha256"])
        self.assertNotEqual(before["configuration_sha256"],
                            after["configuration_sha256"])

    def test_invalid_changed_facts_cannot_build_with_a_stale_bundle(self):
        source, build = self.consumer()
        self.assert_configures(source, build)
        self.assert_builds_and_runs(build)
        bundle = Path((build / "runtime-config-dir.txt").read_text())
        facts = native_facts()
        facts["clock_hz"] = 0
        (source / "cpu.json").write_text(json.dumps(facts) + "\n")
        result = run_process(["cmake", "--build", build, "--parallel", "2"])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("positive uint32", result.stdout + result.stderr)
        self.assertFalse((bundle / "resolved-cpu.json").exists())

    def test_missing_assembly_is_rejected(self):
        for index, call in enumerate(("nexus_add_runtime()\n",
                                      "nexus_add_runtime(ASSEMBLY)\n")):
            with self.subTest(call=call):
                source, build = prepare_consumer(
                    self.directory / str(index), self.entry, call)
                result = self.configure(source, build)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("ASSEMBLY", result.stdout + result.stderr)

    def test_unknown_argument_cannot_override_the_cpu_assembly(self):
        source, build = self.consumer(
            'nexus_add_runtime(ASSEMBLY "runtime.toml" CPU "cortex-m4")\n')
        result = self.configure(source, build)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("known arguments", result.stdout + result.stderr)

    def test_duplicate_assembly_keyword_is_rejected(self):
        source, build = self.consumer(
            'nexus_add_runtime(ASSEMBLY "runtime.toml" '
            'ASSEMBLY "runtime.toml")\n')
        result = self.configure(source, build)
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("exactly one ASSEMBLY", result.stdout + result.stderr)

    def test_cache_cpu_override_is_rejected(self):
        source, build = self.consumer()
        result = self.configure(source, build, "-DNEXUS_CPU_ARCH=cortex-m4")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not a runtime override", result.stdout + result.stderr)

    def test_cache_kernel_policy_overrides_are_rejected(self):
        for index, field in enumerate(("NEXUS_OS_TICK_HZ",
                                       "NEXUS_OS_MEMORY_PROTECTION",
                                       "NEXUS_OS_PROFILE",
                                       "NEXUS_OS_UNKNOWN_FEATURE")):
            with self.subTest(field=field):
                source, build = prepare_consumer(self.directory / str(index),
                                                  self.entry)
                result = self.configure(source, build, f"-D{field}=1")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("not a runtime override", result.stdout + result.stderr)

    def test_second_assembly_cannot_replace_a_resolved_target_graph(self):
        source, build = self.consumer(
            'nexus_add_runtime(ASSEMBLY "runtime.toml")\n'
            'nexus_add_runtime(ASSEMBLY "second.toml")\n')
        (source / "second.toml").write_bytes(
            (source / "runtime.toml").read_bytes())
        result = self.configure(source, build)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("only one resolved Nexus assembly",
                      result.stdout + result.stderr)


class RuntimeInstalledSDKTests(RuntimeConsumerAssertions, unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="runtime source SDK ")
        cls.addClassCleanup(cls.temporary.cleanup)
        cls.directory = Path(cls.temporary.name)
        run_ok(["git", "init", "--quiet", cls.directory])
        (cls.directory / "parent.txt").write_text("unrelated consumer owner\n")
        run_ok(["git", "-C", cls.directory, "add", "parent.txt"])
        run_ok(["git", "-C", cls.directory, "-c", "user.name=SDK test",
                "-c", "user.email=sdk-test@local.invalid", "commit",
                "--quiet", "-m", "independent runtime consumer"])
        original = cls.directory / "initial package"
        cls.prefix = cls.directory / "relocated prefix with spaces"
        run_ok([sys.executable, "-B", ROOT / "cmake/package/package_source_sdk.py",
                "--source", ROOT, "--output", original,
                "--development-fixture", "--host-support", "--backend", "freertos"])
        original.rename(cls.prefix)
        cls.sdk = cls.prefix / "share/nexus/src"
        cls.entry = "find_package(Nexus CONFIG REQUIRED)\n"

    def setUp(self):
        self.consumer_directory = self.directory / self._testMethodName

    def consumer(self):
        return prepare_consumer(self.consumer_directory, self.entry)

    def sdk_configure(self, source, build, fixture=True):
        arguments = [f"-DCMAKE_PREFIX_PATH={self.prefix}"]
        if fixture:
            arguments.append("-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON")
        return self.configure(source, build, *arguments)

    def test_relocated_runtime_component_builds_c_and_cpp_without_checkout(self):
        source, build = self.consumer()
        result = self.sdk_configure(source, build)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assert_builds_and_runs(build)
        self.assert_public_graph(build, original_source=ROOT)
        bundle = Path((build / "runtime-config-dir.txt").read_text())
        self.assertTrue(bundle.is_relative_to(build))

    def test_relocated_crc_rechecks_sdk_before_consumption(self):
        source = self.consumer_directory / "crc"
        manifest = self.sdk / ".nexus-source-sdk.json"
        identity = manifest.read_bytes()
        revision = json.loads(identity)["source_revision"]
        build = self.assert_crc_consumer(
            source, self.sdk, "-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON",
            f"-DNEXUS_EXPECTED_SOURCE_REVISION={revision}")
        target = self.sdk / "components/algorithms/src/crc.c"
        original = target.read_bytes()
        try:
            target.write_bytes(original + b"\n/* changed */\n")
            result = run_process(["cmake", "--build", build, "--parallel", "2"])
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("file identity changed: components/algorithms/src/crc.c",
                          " ".join((result.stdout + result.stderr).split()))
        finally:
            target.write_bytes(original)
        try:
            manifest.unlink()
            result = self.configure(source, build)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("manifest", result.stdout + result.stderr)
        finally:
            manifest.write_bytes(identity)

    def test_discovery_is_idempotent_before_and_after_runtime_assembly(self):
        source, build = prepare_consumer(
            self.consumer_directory, self.entry + self.entry,
            'nexus_add_runtime(ASSEMBLY "runtime.toml")\n' + self.entry)
        result = self.sdk_configure(source, build)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assert_builds_and_runs(build)

    def test_different_sdk_prefixes_cannot_mix_before_runtime_assembly(self):
        second = self.consumer_directory / "second source SDK prefix"
        shutil.copytree(self.prefix, second)
        source = self.consumer_directory / "consumer source"
        build = self.consumer_directory / "consumer build"
        source.mkdir(parents=True)
        (source / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.31)\n"
            "project(two_sdk_sources LANGUAGES C)\n"
            'find_package(Nexus CONFIG REQUIRED PATHS '
            f'"{self.prefix}" NO_DEFAULT_PATH)\n'
            f'set(Nexus_DIR "{second}/lib/cmake/Nexus" CACHE PATH '
            '"second SDK source" FORCE)\n'
            "find_package(Nexus CONFIG REQUIRED)\n"
            'file(WRITE "${CMAKE_BINARY_DIR}/second-source.txt" '
            '"${Nexus_SOURCE_DIR}")\n')
        result = self.configure(source, build,
                                "-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON")
        if result.returncode == 0:
            self.assertEqual((build / "second-source.txt").read_text(),
                             str(second / "share/nexus/src"))
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("only one resolved Nexus source SDK",
                      " ".join((result.stdout + result.stderr).split()))

    def test_development_sdk_requires_explicit_fixture_opt_in(self):
        source, build = self.consumer()
        result = self.sdk_configure(source, build, fixture=False)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("nonpublishable development fixture",
                      result.stdout + result.stderr)

    def test_modified_cpu_resolver_is_rejected_before_runtime_generation(self):
        target = self.sdk / "tools/configure/cpu.py"
        original = target.read_bytes()
        try:
            target.write_bytes(original + b"\n# tampered after packaging\n")
            source, build = self.consumer()
            result = self.sdk_configure(source, build)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("file identity changed: tools/configure/cpu.py",
                          " ".join((result.stdout + result.stderr).split()))
            self.assertFalse((build / "nexus-runtime/generated").exists())
        finally:
            target.write_bytes(original)

    def test_modified_manifest_identity_is_rejected_before_generation(self):
        target = self.sdk / ".nexus-source-sdk.json"
        original = target.read_bytes()
        try:
            manifest = json.loads(original)
            manifest["snapshot_sha256"] = "0" * 64
            target.write_text(json.dumps(manifest) + "\n")
            source, build = self.consumer()
            result = self.sdk_configure(source, build)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("file-map identity changed",
                          result.stdout + result.stderr)
        finally:
            target.write_bytes(original)

    def assert_rehashed_omissions_fail_closed(self, names):
        identity = self.sdk / ".nexus-source-sdk.json"
        original_identity = identity.read_bytes()
        for index, name in enumerate(names):
            with self.subTest(name=name):
                target = self.sdk / name
                original_source = target.read_bytes()
                try:
                    target.unlink()
                    manifest = json.loads(original_identity)
                    manifest["files_sha256"].pop(name)
                    encoded = json.dumps(manifest["files_sha256"],
                                         sort_keys=True, separators=(",", ":"))
                    manifest["snapshot_sha256"] = hashlib.sha256(
                        encoded.encode()).hexdigest()
                    identity.write_text(json.dumps(manifest) + "\n")
                    source, build = prepare_consumer(
                        self.consumer_directory / str(index), self.entry,
                        languages="NONE")
                    result = self.sdk_configure(source, build)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("missing required sources/licenses",
                                  " ".join((result.stdout + result.stderr).split()))
                finally:
                    target.write_bytes(original_source)
                    identity.write_bytes(original_identity)

    def test_rehashed_freertos_bytes_do_not_replace_the_reviewed_kernel(self):
        target = self.sdk / "ext/freertos/tasks.c"
        manifest = self.sdk / ".nexus-source-sdk.json"
        old_data = target.read_bytes()
        old_manifest = manifest.read_bytes()
        try:
            changed = old_data + b"\n/* altered */\n"
            target.write_bytes(changed)
            identity = json.loads(old_manifest)
            identity["files_sha256"]["ext/freertos/tasks.c"] = hashlib.sha256(changed).hexdigest()
            payload = json.dumps(identity["files_sha256"], sort_keys=True, separators=(",", ":"))
            identity["snapshot_sha256"] = hashlib.sha256(payload.encode()).hexdigest()
            manifest.write_text(json.dumps(identity) + "\n")
            source, build = self.consumer()
            result = self.sdk_configure(source, build)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("supplier", result.stdout + result.stderr)
        finally:
            target.write_bytes(old_data)
            manifest.write_bytes(old_manifest)

    def test_rehashed_missing_runtime_and_cpu_mechanisms_fail_closed(self):
        self.assert_rehashed_omissions_fail_closed((
                "cmake/platform/Runtime.cmake", "tools/configure/runtime.py",
                "tools/configure/cpu.py", "tools/configure/kernel.py",
                "arch/include/nexus/arch/atomic.h",
                "arch/include/nexus/arch/features.h",
                "arch/arm/cortex_m/private/mechanisms.h",
                "arch/nx_arch_features.c", "arch/private/features.h",
                "arch/arm/cortex_m/nx_arch_cache.c",
                "arch/arm/cortex_m/nx_arch_mpu.c",
                "arch/arm/cortex_m/nx_arch_security.c"))

    def test_rehashed_missing_kernel_optional_closures_fail_closed(self):
        files = (
            "arch/include/nexus/arch/sleep.h", "os/diagnostic.c",
            "os/private/admission.h", "os/freertos/timebase_lowpower.c",
            "os/freertos/private/ports/timebase_lowpower.h",
            "os/freertos/include/nexus/os/freertos_mpu.h",
            "os/freertos/include/nexus/os/freertos_user.h",
            "os/freertos/include/nexus/os/secure_context.h",
            "os/freertos/mpu/prepare_port.py", "os/freertos/mpu/private.h",
            "os/freertos/mpu/syscalls.c", "os/freertos/mpu/layout.c",
            "os/freertos/secure/Integration.cmake",
            "os/freertos/secure/CMakeLists.txt",
            "os/freertos/secure/config/FreeRTOSConfig.h",
            "os/freertos/secure/private/hardware.h",
            "os/freertos/secure/context.c", "os/freertos/secure/init.c",
            "ext/freertos/portable/GCC/ARM_CM3_MPU/port.c",
            "ext/freertos/portable/GCC/ARM_CM4_MPU/mpu_wrappers_v2_asm.c")
        for core in (23, 33, 55, 85):
            files += (
                f"ext/freertos/portable/GCC/ARM_CM{core}_NTZ/non_secure/mpu_wrappers_v2_asm.c",
                f"ext/freertos/portable/GCC/ARM_CM{core}/non_secure/portasm.c",
                f"ext/freertos/portable/GCC/ARM_CM{core}/secure/secure_context_port.c",
                f"ext/freertos/portable/GCC/ARM_CM{core}/secure/secure_context.h",
                f"ext/freertos/portable/GCC/ARM_CM{core}/secure/secure_init.h",
                f"ext/freertos/portable/GCC/ARM_CM{core}/secure/secure_port_macros.h")
        self.assert_rehashed_omissions_fail_closed(files)

    def test_rehashed_missing_mpu_bootstrap_guard_fails_closed(self):
        self.assert_rehashed_omissions_fail_closed((
            "os/freertos/mpu/guard.c", "os/freertos/mpu/guard_arm.c",
            "os/freertos/mpu/guard.h"))

    def test_rehashed_missing_actual_kernel_port_headers_fail_closed(self):
        files = ("ext/freertos/portable/GCC/ARM_CM0/portasm.h",
                 "ext/freertos/include/timers.h",
                 "ext/freertos/include/event_groups.h",
                 "ext/freertos/include/stream_buffer.h")
        for core in (23, 33, 55, 85):
            for suffix in ("_NTZ", ""):
                files += tuple(
                    f"ext/freertos/portable/GCC/ARM_CM{core}{suffix}/non_secure/{name}"
                    for name in ("portasm.h", "portmacrocommon.h"))
        self.assert_rehashed_omissions_fail_closed(files)

    def assert_package_modes_rejected(self, first, second):
        source = self.consumer_directory / "mode consumer source"
        build = self.consumer_directory / "mode consumer build"
        source.mkdir(parents=True)
        (source / "cpu.json").write_text(json.dumps(native_facts()) + "\n")
        (source / "runtime.toml").write_text(
            'schema_version = 1\ncpu_facts = "cpu.json"\n'
            'backend = "baremetal"\noptimization = "O2"\n')
        (source / "platform.toml").write_bytes(
            (ROOT / "tests/support/native/assemblies/native-empty.toml").read_bytes())
        entries = {
            "Runtime": 'nexus_add_runtime(ASSEMBLY "runtime.toml")\n',
            "Platform": 'nexus_add_platform(ASSEMBLY "platform.toml")\n'}
        (source / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.31)\n"
            "project(mixed_modes LANGUAGES C)\n"
            "find_package(Nexus CONFIG REQUIRED)\n"
            + entries[first] + entries[second])
        result = self.configure(
            source, build, f"-DCMAKE_PREFIX_PATH={self.prefix}",
            "-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON",
            "-DNEXUS_TEST_SUPPORT=ON")
        self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("only one resolved Nexus assembly",
                      " ".join((result.stdout + result.stderr).split()))

    def test_runtime_then_platform_assemblies_cannot_mix(self):
        self.assert_package_modes_rejected("Runtime", "Platform")

    def test_platform_then_runtime_assemblies_cannot_mix(self):
        self.assert_package_modes_rejected("Platform", "Runtime")


if __name__ == "__main__":
    unittest.main()
