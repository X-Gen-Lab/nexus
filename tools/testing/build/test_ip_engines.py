"""Shared engines compile in their owner's context without escaping to users."""

import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
IP = ROOT / "drivers/ip"

PROJECT = """\
cmake_minimum_required(VERSION 3.31)
project(ip_ownership C ASM)
set(NEXUS_TEST_SUPPORT ON CACHE BOOL "")
set(NEXUS_BUILD_TESTS OFF CACHE BOOL "")
set(NEXUS_BUILD_WORKLOAD OFF CACHE BOOL "")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY
    "${Nexus_SOURCE_DIR}/tests/support/native/assemblies/native-empty.toml")
add_executable(probe main.c)
target_link_libraries(probe PRIVATE Nexus::NativeModel)
include("${Nexus_SOURCE_DIR}/cmake/platform/TargetPolicy.cmake")
nexus_apply_target_policy(probe)
nexus_target_warnings(probe STRICT)
"""

CONSUMER = """\
#include "nexus/io/native/model.h"
#if __has_include("can_controller.h") || __has_include("eth_mac.h") || \\
    __has_include("eth_frames_mac.h") || __has_include("usb_device_controller.h") || \\
    __has_include("timer_capture/controller.h") || __has_include("can_validation.h")
#error A private IP or validation header escaped to the external application
#endif
int main(void) { return nx_native_gpio == NULL; }
"""


class SharedEngineTests(unittest.TestCase):
    def command(self, *args):
        result = subprocess.run(
            args, env=dict(os.environ, PYTHONDONTWRITEBYTECODE="1"),
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            timeout=120, check=False, text=True)
        self.assertEqual(result.returncode, 0, result.stdout)
        return result.stdout

    def test_native_engines_are_model_only_and_keep_private_contexts(self):
        engines = {
            IP / "bxcan/can_controller.c": "can_access.h",
            IP / "dwmac/eth_mac.c": "-DNX_ETH_NATIVE",
            IP / "dwmac/eth_frames_mac.c": "-DNX_ETH_FRAMES_NATIVE",
            IP / "dwc_otg_device/usb_device_controller.c": "usb_device_access.h",
        }
        with tempfile.TemporaryDirectory(prefix="nexus ip ") as tmp:
            source = Path(tmp)
            build = source / "build"
            (source / "CMakeLists.txt").write_text(PROJECT, encoding="utf-8")
            (source / "main.c").write_text(CONSUMER, encoding="utf-8")
            self.command("cmake", "-S", source, "-B", build, "-G", "Ninja",
                         f"-DNexus_DIR={ROOT / 'cmake'}",
                         f"-DPython3_EXECUTABLE={sys.executable}")
            self.command("cmake", "--build", build, "--parallel", "2",
                         "--target", "probe", "nexus_platform")
            self.command(build / "probe")
            for target, expected in (("probe", set(engines)),
                                     ("nexus_platform", set())):
                with self.subTest(target=target):
                    data = self.command("ninja", "-C", build, "-t", "inputs",
                                        "-E", target)
                    inputs = {Path(line) for line in data.splitlines()
                              if line.endswith(".c")}
                    shared = {path for path in inputs
                              if path.is_relative_to(IP)
                              or path.is_relative_to(ROOT / "io/private")}
                    self.assertEqual(shared, expected)
            commands = json.loads((build / "compile_commands.json").read_text())
            for path, context in engines.items():
                with self.subTest(engine=path):
                    rows = [row for row in commands if Path(row["file"]) == path]
                    self.assertEqual(len(rows), 1)
                    args = shlex.split(rows[0]["command"])
                    self.assertTrue(any(arg.endswith(context) for arg in args))
                    roots = {Path(arg[2:]) for arg in args
                             if arg.startswith("-I") and Path(arg[2:]).is_relative_to(IP)}
                    self.assertEqual(roots, {path.parent})
