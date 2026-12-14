"""Inspect the real I/O target without compiling an unrelated device domain."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]


class IOSourceSelectionTests(unittest.TestCase):
    def test_uart_wire_public_surface_excludes_provider_register_settings(self):
        compiler = shutil.which("cc")
        self.assertIsNotNone(compiler, "Prepared C compiler is required")
        with tempfile.TemporaryDirectory(prefix="nexus wire boundary ") as folder:
            root = Path(folder)
            sources = {
                "public": ('#include "nexus/io/uart_wire.h"\n'
                           'nx_uart_wire_mode_t mode = NX_UART_WIRE_LIN;\n'),
                "private": ('#include "drivers/uart/stm32f4_uart_wire_config.h"\n'
                            'const nx_stm32_uart_wire_config_t wire = {\n'
                            ' .mode = NX_UART_WIRE_SMARTCARD,\n'
                            ' .prescaler = 21U, .guard_time = 16U };\n'),
                "leaked": ('#include "nexus/io/uart_wire.h"\n'
                           'nx_uart_wire_config_t wire;\n'),
            }
            for name, source in sources.items():
                path = root / (name + ".c")
                path.write_text(source)
                command = [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror",
                           "-pedantic", "-I" + str(ROOT / "io/include"),
                           "-I" + str(ROOT / "core/include"),
                           "-I" + str(ROOT / "soc/stm32/stm32f4"),
                           "-c", str(path), "-o", str(root / (name + ".o"))]
                result = subprocess.run(command, capture_output=True,
                                        text=True, timeout=30)
                with self.subTest(name=name):
                    if name == "leaked":
                        self.assertNotEqual(result.returncode, 0,
                                            "Public wire API leaks raw settings")
                    else:
                        self.assertEqual(result.returncode, 0, result.stderr)

    def sources(self, kinds=(), *, family="stm32f4", components=(),
                external_component=None, required_target=None, broker=False,
                network=False, modes=("irq-byte-event",), extra_domains=(),
                build=False):
        with tempfile.TemporaryDirectory(prefix="nexus io sources ") as folder:
            root = Path(folder)
            controllers = ";".join(f"{kind}/fixture/{mode}"
                                   for kind in kinds for mode in modes)
            project = f'''cmake_minimum_required(VERSION 3.31)
project(io_source_contract LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(NEXUS_SOURCE_DIR "{ROOT}")
set(NEXUS_SOC_FAMILY "{family}")
set(NEXUS_TEST_SUPPORT {"ON" if family == "native" else "OFF"})
set(NEXUS_SELECTED_KINDS "{';'.join(kinds)}")
set(NEXUS_REQUIRED_IO_DOMAINS "{';'.join((*kinds, *extra_domains))}")
set(NEXUS_SELECTED_COMPONENTS "{';'.join(components)}")
set(NEXUS_SELECTED_CONTROLLERS "{controllers}")
add_library(nexus_abi_options INTERFACE)
add_library(nexus_arch INTERFACE)
add_library(Nexus::Arch ALIAS nexus_arch)
add_library(Nexus::ArchCycle ALIAS nexus_arch)
add_library(nexus_build_options INTERFACE)
add_library(nexus_owned_warnings INTERFACE)
add_subdirectory("{ROOT / 'core'}" core EXCLUDE_FROM_ALL)
target_include_directories(nexus_arch INTERFACE "{ROOT / 'arch/include'}")
target_compile_options(nexus_build_options INTERFACE -ffunction-sections)
add_subdirectory("{ROOT / 'io'}" io)
'''
            if "smbus" in components:
                project += f'''
function(nexus_apply_target_policy target)
endfunction()
add_library(nexus_component_bindings INTERFACE)
add_library(nexus_component_api INTERFACE)
add_subdirectory("{ROOT / 'components/buses/smbus'}" smbus EXCLUDE_FROM_ALL)
include("{ROOT / 'cmake/platform/Components.cmake'}")
nexus_resolve_components(selected smbus)
'''
            if broker:
                project += f'''
add_library(nexus_os_wait INTERFACE)
add_subdirectory("{ROOT / 'components/runtime/bus_owner'}" owner EXCLUDE_FROM_ALL)
add_subdirectory("{ROOT / 'components/runtime/user_io_broker'}" broker EXCLUDE_FROM_ALL)
'''
            if network:
                project += f'''
function(nexus_apply_target_policy target)
endfunction()
set(nexus_lwip_source "{ROOT / 'ext/lwip'}")
include("{ROOT / 'components/protocols/network/Profiles.cmake'}")
nexus_lwip_profile("" LwIP LwIPTCP FALSE)
'''
            if external_component == "bmp280":
                project += f'''
add_subdirectory("{ROOT / 'components/devices/bmp280'}" bmp280)
add_executable(consumer main.c)
target_link_libraries(consumer PRIVATE Nexus::BMP280SPI)
'''
                (root / "main.c").write_text('''
#include "nexus/components/bmp280_spi.h"
static nx_result_t transfer(void* context, const uint8_t* tx, uint8_t* rx,
                            size_t count, nx_time_us_t deadline,
                            size_t* transferred) {
    if (count != 2U || tx[0] != 0xd0U || deadline != 10U)
        return NX_ERROR_INVALID;
    ++*(unsigned*)context;
    rx[1] = 0x58U;
    *transferred = count;
    return NX_SUCCESS;
}
int main(void) {
    unsigned calls = 0U;
    const nx_spi_endpoint_ops_t ops = { .transfer = transfer };
    const nx_spi_endpoint_t endpoint = { &ops, &calls };
    nx_bmp280_transport_port_t port =
        nx_bmp280_spi_transport(&endpoint, (nx_clock_t){0});
    const uint8_t tx[] = {0xd0U, 0U};
    uint8_t rx[2] = {0};
    return port.exchange(port.context, tx, rx, 2U, 10U) != NX_SUCCESS ||
           calls != 1U || rx[1] != 0x58U;
}
''')
            elif external_component == "tmp117":
                project += f'''
function(nexus_apply_target_policy target)
endfunction()
add_subdirectory("{ROOT / 'components/devices/tmp117'}" tmp117)
add_executable(consumer main.c)
target_link_libraries(consumer PRIVATE Nexus::TMP117I2C)
'''
                (root / "main.c").write_text('''
#include "nexus/components/tmp117_i2c.h"
static nx_time_us_t now(void* context) { (void)context; return 1U; }
static nx_result_t exchange(void* context, nx_i2c_message_t* messages,
                           size_t count, nx_time_us_t deadline,
                           size_t* transferred) {
    if (count != 2U || deadline != 10U || messages[0].length != 1U ||
        messages[1].length != 2U || !messages[1].read)
        return NX_ERROR_INVALID;
    ++*(unsigned*)context;
    messages[1].buffer.rx[0] = 0x12U;
    messages[1].buffer.rx[1] = 0x34U;
    *transferred = 3U;
    return NX_SUCCESS;
}
int main(void) {
    unsigned calls = 0U;
    const nx_i2c_endpoint_ops_t ops = { .transaction = exchange };
    const nx_i2c_endpoint_t endpoint = { &ops, &calls };
    nx_clock_t clock = { .read = now, .context = &calls };
    nx_tmp117_transport_port_t port = nx_tmp117_i2c_transport(&endpoint, clock);
    const uint8_t tx = 0U;
    uint8_t rx[2] = {0};
    nx_result_t result = port.exchange(port.context, &tx, 1U, rx, 2U, 10U);
    return result != NX_SUCCESS || calls != 1U || rx[0] != 0x12U ||
           rx[1] != 0x34U;
}
''')
            elif required_target is not None:
                (root / "main.c").write_text("int probe(void) { return 0; }\n")
                project += f'''
add_library(consumer STATIC main.c)
target_link_libraries(consumer PRIVATE {required_target})
'''
            (root / "CMakeLists.txt").write_text(project)
            environment = dict(os.environ)
            environment["PATH"] = (str(ROOT / ".venv/bin") + os.pathsep +
                                   environment.get("PATH", ""))
            cmake = shutil.which("cmake", path=environment["PATH"])
            self.assertIsNotNone(cmake, "Prepared CMake is required")
            command = [cmake, "-S", str(root), "-B", str(root / "build"),
                       "-G", "Ninja"]
            result = subprocess.run(command, env=environment,
                                    capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0,
                             result.stdout + result.stderr)
            ninja = shutil.which("ninja", path=environment["PATH"])
            self.assertIsNotNone(ninja, "Prepared Ninja is required")
            target = ("consumer" if external_component or required_target
                      else "nexus_io")
            build = build or bool(external_component)
            action = ["-v", "-j1"] if build else ["-t", "commands"]
            result = subprocess.run(
                [ninja, "-C", str(root / "build"), *action, target],
                env=environment, capture_output=True, text=True, timeout=60)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            command_output = result.stdout
            if external_component:
                result = subprocess.run([str(root / "build/consumer")],
                                        capture_output=True, text=True,
                                        timeout=10)
                self.assertEqual(result.returncode, 0,
                                 result.stdout + result.stderr)
            sources = set()
            for line in command_output.splitlines():
                if " -c " not in line:
                    continue
                arguments = shlex.split(line)
                if "-c" not in arguments:
                    continue
                source = Path(arguments[arguments.index("-c") + 1])
                if source.is_relative_to(ROOT / "io"):
                    sources.add(source.relative_to(ROOT / "io").as_posix())
                    if build:
                        self.assertIn("-o", arguments)
                        self.assertTrue((root / "build" / arguments[
                            arguments.index("-o") + 1]).is_file(), source)
            return sources

    def test_empty_platform_has_no_device_api_or_transport_mechanism(self):
        self.assertEqual(self.sources(), {
            "src/mechanisms/diagnostic.c", "src/mechanisms/observation.c"})

    def test_gpio_does_not_compile_communication_adc_or_streams(self):
        self.assertEqual(self.sources(("gpio",)), {
            "src/api/gpio.c", "src/api/pin_state.c",
            "src/mechanisms/diagnostic.c", "src/mechanisms/observation.c"})

    def test_irq_uart_builds_only_byte_api_format_and_wake(self):
        self.assertEqual(self.sources(("uart",), build=True), {
            "src/api/uart.c", "src/api/uart_format.c",
            "src/mechanisms/wake.c", "src/mechanisms/diagnostic.c",
            "src/mechanisms/observation.c"})

    def test_word_uart_builds_its_own_api_without_stream_or_rs485(self):
        sources = self.sources(("uart",), modes=("irq-words",),
                               extra_domains=("uart_word",), build=True)
        self.assertIn("src/api/uart_word.c", sources)
        self.assertIn("src/api/uart_format.c", sources)
        self.assertNotIn("src/mechanisms/stream.c", sources)
        self.assertNotIn("src/mechanisms/uart_rs485.c", sources)

    def test_block_uart_keeps_stream_without_rs485_or_word(self):
        sources = self.sources(("uart",), modes=("irq-blocks",),
                               extra_domains=("uart_stream",), build=True)
        self.assertIn("src/mechanisms/stream.c", sources)
        self.assertIn("src/mechanisms/stream_profile.c", sources)
        self.assertIn("src/mechanisms/wake.c", sources)
        self.assertNotIn("src/mechanisms/dma.c", sources)
        self.assertNotIn("src/mechanisms/frame_stream.c", sources)
        self.assertNotIn("src/api/uart_word.c", sources)
        self.assertNotIn("src/mechanisms/uart_rs485.c", sources)

    def test_ports_do_not_choose_dma_or_irq_helpers_for_the_provider(self):
        sources = self.sources(
            required_target="Nexus::IOStream Nexus::IOUSBDevice Nexus::IOUSBHost "
                            "Nexus::IOImage Nexus::IODisplay Nexus::IOTimerCapture "
                            "Nexus::IOAdvancedPWM Nexus::IOPWMGroup "
                            "Nexus::IORTC Nexus::IOLPTIM", build=True)
        self.assertIn("src/api/rtc.c", sources)
        self.assertIn("src/api/lptim.c", sources)
        self.assertNotIn("src/mechanisms/dma.c", sources)
        self.assertNotIn("src/mechanisms/wake.c", sources)

    def test_frame_stream_keeps_dma_drain_without_irq_signalling(self):
        sources = self.sources(required_target="Nexus::IOFrameStream", build=True)
        self.assertIn("src/mechanisms/dma.c", sources)
        self.assertNotIn("src/mechanisms/wake.c", sources)

    def test_required_domains_are_independent_of_provider_mode_names(self):
        sources = self.sources(("uart",), modes=("irq-blocks",),
                               extra_domains=("uart_word",), build=True)
        self.assertIn("src/api/uart_word.c", sources)
        self.assertNotIn("src/mechanisms/stream.c", sources)

    def test_selected_platform_keeps_hardware_without_unrelated_dispatch(self):
        cases = (
            ("io_evolution_assembly/f407-uart9n1-probe", "uart_word.c",
             {"uart_word.c", "cycle_probe.c"},
             {"cycle_probe_service.c", "spi.c", "spi_dma_transaction.c", "dma.c"}),
            ("declared_io_assembly/ve-duplex-continuous", "uart_receive.c",
             {"dma.c", "stream.c"}, {"uart_rs485.c", "uart_word.c"}),
            ("adc_group_assembly/ve-dual-regular", "adc_group.c",
             {"adc_group.c", "adc_format.c"}, {"adc.c"}),
            ("f407_pwm_adc/finite", "timer_waveform.c",
             {"pwm_adc.c", "adc_format.c"}, {"pwm_group.c", "wake.c", "adc.c"}),
            ("stm32f1_pwm_adc/f103rb-cycle", "advanced_pwm.c",
             {"pwm_adc.c", "adc_format.c"}, {"advanced_pwm.c", "wake.c", "adc.c"}),
            ("stm32f1_pma_device/f103rb", "pma.c",
             {"usb_device.c"}, {"dma.c", "wake.c"}),
            ("gd32f470_usbhost/fs", "host.c",
             {"usb_host.c"}, {"dma.c", "wake.c"}),
            ("usb_host_assembly/stm32-ve-fs", "usb_host.c",
             {"usb_host.c", "dma.c", "wake.c"}, set()),
            ("f407_capture_audio/ve-raw12-duplex", "capture.c",
             {"frame_stream.c", "dma.c"}, {"wake.c"}),
        )
        for name, driver, required, unrelated in cases:
            with self.subTest(assembly=name), tempfile.TemporaryDirectory() as folder:
                build = Path(folder)
                assembly = ROOT / "tests/integration/assemblies" / (name + ".toml")
                for command in (
                    ["cmake", "-S", ROOT, "-B", build, "-G", "Ninja",
                     f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'cmake/toolchains/arm-gcc.cmake'}",
                     f"-DNEXUS_ASSEMBLY_FILE={assembly}", "-DNEXUS_BUILD_TESTS=OFF",
                     "-DNEXUS_BUILD_WORKLOAD=OFF", "-DCMAKE_BUILD_TYPE=Release"],
                    ["cmake", "--build", build, "--target", "nexus_platform",
                     "--parallel", "2"],
                ):
                    result = subprocess.run(command, capture_output=True,
                                            text=True, timeout=120)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertTrue(any((build / "soc").rglob(driver + ".obj")), driver)
                compiled = {obj.stem for obj in (build / "io").rglob("*.c.obj")}
                self.assertLessEqual(required, compiled)
                self.assertFalse(unrelated & compiled, sorted(compiled))

    def test_raw_cycle_probe_needs_no_service_or_transport(self):
        self.assertEqual(self.sources(required_target="Nexus::IOCycleProbeRaw",
                                      build=True), {"src/mechanisms/cycle_probe.c"})

    def test_cycle_probe_selects_only_its_two_service_domains(self):
        uart = self.sources(family="native", required_target="Nexus::IOUARTWord")
        spi = self.sources(family="native", required_target="Nexus::IOSPIDMATransaction")
        probe = self.sources(family="native", required_target="Nexus::IOCycleProbe",
                             build=True)
        self.assertIn("src/api/uart_word.c", uart)
        self.assertIn("src/mechanisms/spi_dma_transaction.c", spi)
        self.assertEqual(probe, uart | spi | {"src/mechanisms/cycle_probe.c",
                                              "src/mechanisms/cycle_probe_service.c"})

    def test_explicit_rs485_target_needs_no_selected_uart(self):
        sources = self.sources(("gpio",), required_target="Nexus::IOUARTRS485",
                               build=True)
        self.assertIn("src/mechanisms/uart_rs485.c", sources)
        self.assertIn("src/api/gpio.c", sources)
        self.assertIn("src/api/uart.c", sources)
        self.assertNotIn("src/api/uart_word.c", sources)
        self.assertNotIn("src/mechanisms/stream.c", sources)

    def test_spi_polling_builds_only_the_byte_port(self):
        sources = self.sources(("spi",), modes=("short-poll",), build=True)
        self.assertEqual(sources, {"src/api/spi.c", "src/mechanisms/diagnostic.c",
                                   "src/mechanisms/observation.c"})

    def test_bmp280_builds_only_the_byte_port_for_a_caller_owned_provider(self):
        self.assertEqual(self.sources(("gpio",), external_component="bmp280"),
                         {"src/api/spi.c"})

    def test_spi_segments_frames_and_async_do_not_require_dma(self):
        for domain, source in (("spi_transaction", "src/mechanisms/spi_transaction.c"),
                               ("spi_frames", "src/api/spi_frames.c"),
                               ("spi_async", "src/api/spi_async.c")):
            with self.subTest(domain=domain):
                sources = self.sources(("spi",), extra_domains=(domain,), build=True)
                self.assertIn(source, sources)
                self.assertFalse(any("dma" in name for name in sources))

    def test_spi_dma_transaction_builds_sequence_binding_and_dispatch(self):
        sources = self.sources(("spi",), extra_domains=("spi_dma_transaction",),
                               build=True)
        self.assertLessEqual({"src/mechanisms/spi_dma_owner_binding.c",
                              "src/mechanisms/spi_dma_sequence.c",
                              "src/mechanisms/spi_dma_transaction.c"}, sources)
        self.assertNotIn("src/api/spi_async.c", sources)
        self.assertNotIn("src/api/spi_frames.c", sources)
        self.assertNotIn("src/mechanisms/spi_transaction.c", sources)

    def test_scalar_adc_builds_without_stream_storage(self):
        sources = self.sources(("adc",), modes=("low-rate-scan",), build=True)
        self.assertIn("src/api/adc.c", sources)
        self.assertIn("src/mechanisms/adc_format.c", sources)
        self.assertNotIn("src/mechanisms/adc_observer.c", sources)
        self.assertNotIn("src/mechanisms/stream.c", sources)
        self.assertNotIn("src/mechanisms/adc_stream_profile.c", sources)

    def test_adc_blocks_keep_stream_profile_storage(self):
        sources = self.sources(("adc",), modes=("trigger-dma",),
                               extra_domains=("adc_stream",), build=True)
        self.assertIn("src/mechanisms/stream.c", sources)
        self.assertIn("src/mechanisms/adc_stream_profile.c", sources)
        self.assertNotIn("src/mechanisms/frame_stream.c", sources)
        self.assertNotIn("src/mechanisms/stream_profile.c", sources)

    def test_frame_consumers_keep_geometry_and_stream_storage(self):
        for domain in ("audio", "capture", "timer_sequence"):
            with self.subTest(domain=domain):
                sources = self.sources((domain,), build=True)
                self.assertIn("src/mechanisms/frame_stream.c", sources)
                self.assertIn("src/mechanisms/stream.c", sources)

    def test_timer_pulse_needs_no_stream_or_dma(self):
        self.assertEqual(self.sources(required_target="Nexus::IOTimerPulse",
                                      build=True), {"src/api/timer_pulse.c"})

    def test_explicit_target_keeps_its_public_io_dependency(self):
        sources = self.sources(required_target="Nexus::IOFlash", build=True)
        self.assertIn("src/api/flash.c", sources)
        self.assertIn("src/mechanisms/flash_region.c", sources)
        self.assertNotIn("src/api/flash_maintenance.c", sources)
        self.assertNotIn("src/api/usb_device.c", sources)

    def test_block_and_companion_ports_only_build_the_requested_dispatch(self):
        for target, companion in (("Nexus::IOBlock", set()),
                                  ("Nexus::IOBlockAsync", {"src/api/block_async.c"}),
                                  ("Nexus::IOSDIO", {"src/api/sdio_io.c"})):
            with self.subTest(target=target):
                self.assertEqual(self.sources(required_target=target, build=True),
                                 {"src/api/block.c"} | companion)

    def test_native_platform_builds_only_selected_models(self):
        with tempfile.TemporaryDirectory(prefix="native platform ") as folder:
            root = Path(folder)
            build = root / "build"
            uart = ROOT / "tests/support/native/assemblies/native-uart.toml"
            (root / "assembly.toml").write_text(
                uart.read_text() +
                '\n[gpio.led]\nbinding = "led0"\nmode = "output"\n')
            (root / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.31)\n'
                'project(native_models LANGUAGES C ASM)\n'
                'find_package(Nexus CONFIG REQUIRED)\n'
                'nexus_add_platform(ASSEMBLY "assembly.toml")\n'
                'nexus_add_firmware(app SOURCES main.c)\n'
                'nexus_add_firmware(models SOURCES main.c '
                'LIBRARIES Nexus::NativeModel)\n')
            (root / "main.c").write_text(
                '#include "nexus_bindings.h"\n'
                'int main(void) {\n'
                '    return nx_platform_start().primary != NX_SUCCESS ||\n'
                '           nx_platform_stop() != NX_SUCCESS;\n'
                '}\n')

            def run(*args):
                result = subprocess.run(args, capture_output=True, text=True,
                                        timeout=120)
                self.assertEqual(result.returncode, 0,
                                 result.stdout + result.stderr)
                return result.stdout

            run("cmake", "-S", root, "-B", build, "-G", "Ninja",
                f"-DNexus_DIR={ROOT / 'cmake'}", "-DNEXUS_TEST_SUPPORT=ON")
            run("cmake", "--build", build, "--target", "app", "--parallel", "1")
            run(build / "bin/app")
            objects = {path.stem for path in build.rglob("*.c.*")
                       if path.suffix in {".o", ".obj"}}
            self.assertLessEqual({"gpio.c", "uart.c"}, objects)
            engines = {"can_controller.c", "eth_mac.c", "eth_frames_mac.c",
                       "usb_device_controller.c"}
            unrelated = engines | {"adc.c", "can.c", "ethernet.c", "flash.c",
                                   "rtc_lptim.c", "spi.c", "uart_word.c",
                                   "usb_device.c"}
            self.assertFalse(objects & unrelated, sorted(objects))
            # A second target can request the complete standalone fixtures in
            # this same graph, even when its Board lacks those controllers.
            commands = run("ninja", "-C", build, "-t", "commands", "models")
            for source in unrelated:
                self.assertIn(source, commands)

    def test_native_model_retains_the_complete_public_contract(self):
        sources = self.sources(family="native")
        self.assertIn("src/api/usb_device.c", sources)
        self.assertIn("src/api/ethernet_frames.c", sources)
        self.assertIn("src/mechanisms/frame_stream.c", sources)
        self.assertIn("src/mechanisms/i2c_bus_clear.c", sources)

    def test_explicit_component_accepts_a_caller_owned_provider(self):
        self.assertEqual(self.sources(("gpio",), external_component="tmp117"),
                         {"src/api/i2c.c"})

    def test_smbus_assembly_and_binding_usage_follow_selected_endpoints(self):
        sync = {"src/api/i2c.c"}
        both = sync | {"src/api/i2c_async.c", "src/mechanisms/wake.c"}
        automatic = "${selected} nexus_component_bindings nexus_component_api"
        for modes, domains, target, expected in (
                (("smbus-host-poll",), (), automatic, sync),
                (("irq-messages",), ("i2c_async",), automatic, both),
                (("smbus-host-poll", "irq-messages"), ("i2c_async",), automatic, both),
                (("smbus-host-poll",), (), "Nexus::SMBus", both)):
            with self.subTest(modes=modes, target=target):
                self.assertEqual(self.sources(
                    ("i2c",), components=("smbus",), modes=modes,
                    extra_domains=domains, required_target=target, build=True),
                    expected)

    def test_i2c_async_recovery_and_target_are_independent(self):
        for target, expected in (
                ("Nexus::IOI2CAsync", {"src/api/i2c.c", "src/api/i2c_async.c",
                                       "src/mechanisms/wake.c"}),
                ("Nexus::IOI2CBusClear", {"src/mechanisms/i2c_bus_clear.c"}),
                ("Nexus::IOI2CTarget", {"src/api/i2c_target.c"})):
            with self.subTest(target=target):
                self.assertEqual(self.sources(required_target=target, build=True),
                                 expected)

    def test_scalar_broker_does_not_select_uart_or_aggregate_io(self):
        self.assertEqual(self.sources(("gpio", "uart"), broker=True,
                                     required_target="Nexus::UserIoBroker"), {
            "src/api/gpio.c", "src/api/pin_state.c"})

    def test_async_broker_explicitly_selects_existing_uart_owner(self):
        sources = self.sources(("gpio",), broker=True,
                               required_target="Nexus::UserIoAsync")
        self.assertIn("src/api/uart.c", sources)
        self.assertNotIn("src/mechanisms/stream.c", sources)
        self.assertNotIn("src/api/i2c.c", sources)

    def test_tcp_keeps_ethernet_without_selected_uart(self):
        sources = self.sources(("uart",), network=True,
                               required_target="Nexus::LwIPTCP")
        self.assertIn("src/api/ethernet_frames.c", sources)
        self.assertNotIn("src/api/uart.c", sources)


if __name__ == "__main__":
    unittest.main()
