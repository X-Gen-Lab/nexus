"""Every source-consuming CMake entry rechecks actual SDK bytes."""

from __future__ import annotations

import contextlib
import hashlib
import importlib.util
import io
import json
import os
import signal
import shlex
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import tomllib
import unittest
from unittest.mock import patch as mock_patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))

from tools.dev import process as maintained_process
from tools.evidence.common import file_identity

ACTUAL_PROCESS_RUN = maintained_process.run


class SDKPublicCompileInputTests(unittest.TestCase):
    """Exercise argv and canonical source boundaries without compiling models."""

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="SDK include paths ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.sdk = self.root / "external soc/vendors tree/sdk"
        self.build = self.root / "product -DSTM32 name/build"
        self.build.mkdir(parents=True)
        self.public = (self.sdk / "soc/stm32/stm32f4/include")
        (self.public / "nexus/soc").mkdir(parents=True)
        (self.public.parent / "CMakeLists.txt").write_text(
            "# Maintained SoC exports its sibling include directory.\n")
        self.private = self.sdk / "soc/stm32/stm32f4"
        self.private.mkdir(parents=True, exist_ok=True)
        specification = importlib.util.spec_from_file_location(
            "include_boundary_consumer", ROOT / "cmake/package/verify_consumers.py")
        self.consumer = importlib.util.module_from_spec(specification)
        specification.loader.exec_module(self.consumer)

    def private_input(self, arguments, *, command=False,
                      composition_includes=()):
        entry = {"file": str(self.build / "main.c"),
                 "directory": str(self.build)}
        argv = ["cc", *map(str, arguments), "-c", str(self.build / "main.c")]
        entry["command" if command else "arguments"] = (
            shlex.join(argv) if command else argv)
        options = ({"composition_includes": composition_includes}
                   if composition_includes else {})
        return self.consumer.private_compile_inputs(entry, self.sdk, **options)

    def test_public_chip_include_and_kernel_exports_remain_public(self):
        paths = [self.public, self.public / "nexus/soc",
                 self.sdk / "ext/freertos/include",
                 self.sdk / "ext/freertos/portable/GCC/ARM_CM4F",
                 self.sdk / "ext/threadx/common/inc",
                 self.sdk / "ext/threadx/ports/cortex_m4/gnu/inc",
                 self.sdk / "os/threadx/config"]
        for path in paths:
            for command in (False, True):
                with self.subTest(path=path, command=command):
                    self.assertFalse(self.private_input(["-I", path], command=command))

    def test_flat_algorithm_public_tree_does_not_authorize_its_backend(self):
        public = self.sdk / "components/algorithms/include"
        (public / "nexus/algorithms").mkdir(parents=True)
        for command in (False, True):
            with self.subTest(command=command):
                self.assertFalse(self.private_input(["-I", public], command=command))
                self.assertTrue(self.private_input(
                    ["-I", self.sdk / "components/algorithms/cmsis_dsp"],
                    command=command))
                self.assertTrue(self.private_input(
                    ["-I", self.sdk / "vendors/arm/CMSIS_DSP/Include"],
                    command=command))

    def test_platform_mechanism_authorizes_only_its_public_include(self):
        package = self.sdk / "platform/clock_domain"
        public = package / "include"
        (public / "nexus/platform").mkdir(parents=True)
        for command in (False, True):
            with self.subTest(command=command):
                self.assertFalse(self.private_input(["-I", public], command=command))
                for path in (package.parent, package, package / "src",
                             package / "private/guard", package / "private/lifecycle",
                             public / "nexus/platform", self.sdk / "platform/other/include"):
                    with self.subTest(path=path):
                        self.assertTrue(self.private_input(["-I", path], command=command))

    def test_clock_owner_storage_compiles_with_only_public_headers(self):
        source = self.root / "clock-owner.c"
        source.write_text(
            '#include "nexus/platform/clock_domain_owner.h"\n'
            '#if __has_include("clock_domain_impl.h") || '
            '__has_include("nexus/platform/clock_domain_guard.h") || '
            '__has_include("nexus/platform/clock_domain_sleep.h") || '
            '__has_include("nexus/platform/clock_domain_lifecycle.h")\n'
            '#error Private clock protocol leaked into the owner closure\n'
            '#endif\n'
            'static nx_clock_domain_t domain;\n'
            'nx_result_t construct_clock_owner(void);\n'
            'nx_result_t construct_clock_owner(void) {\n'
            '    return nx_clock_domain_construct(&domain, 2);\n'
            '}\n')
        environment = os.environ.copy()
        for key in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH"):
            environment.pop(key, None)
        public = ROOT / "platform/clock_domain/include"
        core = ROOT / "core/include"
        for language, compiler, standard in (("c", "cc", "c11"),
                                              ("c++", "c++", "c++17")):
            with self.subTest(language=language):
                tool = shutil.which(compiler)
                self.assertIsNotNone(tool, "Prepared host compiler required")
                command = [tool, "-x", language, f"-std={standard}",
                           "-Wall", "-Wextra", "-Werror", "-Wpedantic",
                           "-I", str(public), "-I", str(core),
                           "-fsyntax-only", str(source)]
                result = subprocess.run(command, env=environment, text=True,
                                        capture_output=True, timeout=30)
                self.assertEqual(result.returncode, 0,
                                 result.stdout + result.stderr)

    def test_eeprom_cpp_requires_the_recorded_source_and_embedded_flags(self):
        profile = next(item for item in self.consumer.EEPROM_CONSUMERS if not item.arm)
        source = self.root / "main.cpp"
        flags = ["c++", "-std=c++17", "-fno-exceptions", "-fno-rtti"]

        def verify(arguments):
            rows = [{"file": str(source), "directory": str(self.build),
                     "arguments": flags + arguments}]
            self.consumer.check_service_compiles(
                rows, rows, self.sdk, {"enum_abi": "native-int"}, profile,
                cpp_source=source)

        verify(["-c", str(source)])
        for arguments in (["-c", str(self.root / "another.cpp")],
                          ["-frtti", "-c", str(source)],
                          ["-fexceptions", "-c", str(source)]):
            with self.subTest(arguments=arguments), self.assertRaises(ValueError):
                verify(arguments)

    def test_f407_soc_public_export_accepts_directories_and_headers(self):
        for root in (self.sdk, ROOT):
            public = root / "soc/stm32/stm32f4/include"
            for option, path in (
                    ("-I", public),
                    ("-include", public / "nexus/soc/stm32f4_power.h")):
                with self.subTest(root=root, option=option):
                    self.assertFalse(self.private_input(
                        [option, path], command=True))

    def test_f407_soc_public_export_keeps_implementation_boundaries(self):
        package = self.sdk / "soc/stm32/stm32f4"
        paths = (self.sdk / "soc", package, package / "private",
                 package / "drivers", package / "include-other",
                 package / "include/../private",
                 package / "include/nexus/private",
                 package / "include/nexus/vendors",
                 self.sdk / "soc/stm32/stm32g4/include")
        for path in paths:
            with self.subTest(path=path):
                self.assertTrue(self.private_input(["-I", path]))

    def test_f407_soc_public_export_keeps_alias_and_override_checks(self):
        public = self.sdk / "soc/stm32/stm32f4/include"
        public.mkdir(parents=True, exist_ok=True)
        relative = os.path.relpath(public, self.build)
        self.assertFalse(self.private_input(["-I", relative], command=True))
        alias = public / "alias"
        alias.symlink_to(self.private, target_is_directory=True)
        self.assertTrue(self.private_input(["-I", alias]))
        self.assertTrue(self.private_input(["-I", public, "-DSTM32F407xx"]))
        entry = {"file": str(self.build / "main.c"),
                 "directory": str(self.build),
                 "arguments": ["cc", "-I", str(public)]}
        self.assertTrue(self.consumer.private_compile_inputs(
            entry, self.sdk, extra_private=(public,)))

    def test_shared_ip_includes_remain_private_after_relocation(self):
        for root in (self.sdk, ROOT):
            directory = root / "soc/stm32/common/i2c_v1_async"
            for option, path in (("-I", directory),
                                 ("-isystem", directory),
                                 ("-include", directory / "i2c_v1_async.h")):
                for command in (False, True):
                    with self.subTest(root=root, option=option,
                                      command=command):
                        self.assertTrue(self.private_input(
                            [option, path], command=command))

    def test_real_implementation_inputs_and_aliases_are_private(self):
        paths = [self.sdk, self.sdk / "components", self.sdk / "soc", self.private,
                 self.sdk / "vendors/st/stm32f4_hal/Inc",
                 self.sdk / "io/private",
                 self.public.parent, self.public.parent / "src",
                 self.public.parent / "private",
                 self.public.parent / "src/include",
                 self.public.parent / "other/include",
                 self.public / "../private",
                 self.sdk / "components/../soc/stm32/stm32f4"]
        for option in ("-I", "-isystem", "-iquote", "-idirafter", "-include", "-imacros"):
            for path in paths:
                for joined in (False, True):
                    with self.subTest(option=option, path=path, joined=joined):
                        args = [option + str(path)] if joined else [option, path]
                        self.assertTrue(self.private_input(args))

    def test_relative_and_symlink_paths_use_real_sdk_boundaries(self):
        relative = os.path.relpath(self.private, self.build)
        self.assertTrue(self.private_input(["-isystem", relative], command=True))
        public_relative = os.path.relpath(self.public, self.build)
        self.assertFalse(self.private_input(["-I" + public_relative]))
        alias = self.public / "hidden"
        alias.symlink_to(self.private, target_is_directory=True)
        self.assertTrue(self.private_input(["-I", alias]))
        outside = self.root / "another SDK/soc/private/vendors"
        outside.mkdir(parents=True)
        self.assertFalse(self.private_input(["-I", outside], command=True))
        lookalike = self.sdk.with_name(self.sdk.name + "-other") / "soc/private"
        self.assertFalse(self.private_input(["-I", lookalike]))

    def test_chip_definitions_are_options_instead_of_path_substrings(self):
        for arguments in (["-DSTM32F407xx"], ["-D", "GD32F470"],
                          ["-Wp,-DSTM32F407xx"], ["-Wp,-D,GD32F470"],
                          ["-Xpreprocessor", "-DSTM32F407xx"]):
            with self.subTest(arguments=arguments):
                self.assertTrue(self.private_input(arguments))
        self.assertFalse(self.private_input(["-I", self.build]))
        self.assertFalse(self.private_input(["-DPRODUCT_PATH=-DSTM32-example"]))

    def test_forwarded_includes_and_arguments_override_command_text(self):
        self.assertTrue(self.private_input(["-Wp,-I," + str(self.private)]))
        self.assertTrue(self.private_input(
            ["-Xpreprocessor", "-isystem", "-Xpreprocessor", self.private]))
        entry = {"file": str(self.build / "main.c"), "directory": str(self.build),
                 "arguments": ["cc", "-I", str(self.private)],
                 "command": "cc -I" + shlex.quote(str(self.public))}
        self.assertTrue(self.consumer.private_compile_inputs(entry, self.sdk))
        entry["arguments"] = ["cc", "-I", str(self.public)]
        entry["command"] = "cc -I" + shlex.quote(str(self.private))
        self.assertFalse(self.consumer.private_compile_inputs(entry, self.sdk))

    def test_categorized_component_public_exports_need_no_local_cmake_file(self):
        packages = ("runtime/bus_owner", "devices/bmp280", "services/log",
                    "services/storage", "protocols/modbus", "buses/onewire")
        for name in packages:
            with self.subTest(component=name):
                public = self.sdk / "components" / name / "include"
                (public / "nexus/components").mkdir(parents=True)
                self.assertFalse(self.private_input(["-I", public]))
                self.assertFalse(self.private_input(
                    ["-include", public / "nexus/components/probe.h"]))

    def test_categorized_component_roots_and_implementation_are_private(self):
        for name in ("runtime/bus_owner", "devices/bmp280", "services/log",
                     "protocols/modbus", "buses/onewire"):
            package = self.sdk / "components" / name
            for path in (package.parent, package, package / "src",
                         package / "port", package / "profile",
                         package / "include-other", package / "src/include",
                         package / "include/../src"):
                for option in ("-I", "-isystem", "-include"):
                    with self.subTest(component=name, path=path, option=option):
                        self.assertTrue(self.private_input([option, path]))

    def test_component_public_shape_requires_an_owned_include_tree(self):
        for path in (self.sdk / "components/runtime/unowned/include",
                     self.sdk / "components/runtime/unowned/include/nexus"):
            with self.subTest(path=path):
                self.assertTrue(self.private_input(["-I", path]))

    def test_native_model_include_requires_exact_explicit_composition(self):
        model = self.sdk / 'tests/support/native/include'
        model.mkdir(parents=True)
        self.assertTrue(self.private_input(['-I', model]))
        self.assertFalse(self.private_input(
            ['-I', model], composition_includes=(model,)))
        alias = model.with_name('model-alias')
        alias.symlink_to(model, target_is_directory=True)
        for path in (model / '../include', alias, model / 'nexus',
                     model / '../drivers', ROOT / 'tests/support/native/include'):
            with self.subTest(path=path):
                self.assertTrue(self.private_input(
                    ['-I', path], composition_includes=(model, path)))
        for option in ('-include', '-imacros', '-include-pch'):
            with self.subTest(option=option):
                self.assertTrue(self.private_input(
                    [option, model / 'nexus/io/native/model.h'],
                    composition_includes=(model,)))

    def test_storage_composition_directory_is_exact_for_each_source_root(self):
        sdk_port = self.sdk / "components/protocols/network/port"
        sdk_port.mkdir(parents=True)
        checkout_port = ROOT / "components/protocols/network/port"
        for path, other in ((sdk_port, checkout_port),
                            (checkout_port, sdk_port)):
            for option in ("-I", "-isystem", "-iquote", "-idirafter"):
                with self.subTest(path=path, option=option):
                    self.assertTrue(self.private_input([option, path]))
                    self.assertFalse(self.private_input(
                        [option, path], composition_includes=(path,)))
                    self.assertTrue(self.private_input(
                        [option, path], composition_includes=(other,)))

    def test_storage_composition_keeps_forced_and_private_inputs_rejected(self):
        port = self.sdk / "components/protocols/network/port"
        port.mkdir(parents=True)
        alias = port.with_name("storage-alias")
        alias.symlink_to(port, target_is_directory=True)
        private_alias = port / "provider-alias"
        private_alias.symlink_to(self.private, target_is_directory=True)
        paths = (alias, private_alias, port / "../port", port / "../src",
                 port / "nested", port / "lwipopts.h", port / "private",
                 port / "vendors", port.parents[1] / "mqtt/port")
        for path in paths:
            with self.subTest(path=path):
                self.assertTrue(self.private_input(
                    ["-I", path], composition_includes=(port, path)))
        for option in ("-include", "-imacros", "-include-pch"):
            for path in (port, port / "lwipopts.h"):
                with self.subTest(option=option, path=path):
                    self.assertTrue(self.private_input(
                        [option, path], composition_includes=(port,)))
        self.assertTrue(self.private_input(
            ["-I", port, "-DSTM32F407xx"], composition_includes=(port,)))
        entry = {"file": str(self.build / "main.c"),
                 "directory": str(self.build),
                 "arguments": ["cc", "-I", str(port)]}
        self.assertTrue(self.consumer.private_compile_inputs(
            entry, self.sdk, extra_private=(port,),
            composition_includes=(port,)))
        for args in (["@opaque.rsp"], ["-Xclang", "-internal-isystem", port]):
            with self.subTest(arguments=args), self.assertRaises(ValueError):
                self.private_input(args, composition_includes=(port,))

    def test_storage_composition_rejects_relative_forced_header_search(self):
        port = self.sdk / "components/protocols/network/port"
        port.mkdir(parents=True)
        forwarded = (["-include", "lwipopts.h"],
                     ["-imacros", "lwipopts.h"],
                     ["-include-pch", "profile.pch"],
                     ["-include", self.public / "../include/nexus/soc/probe.h"],
                     ["-Wp,-include,lwipopts.h"],
                     ["-Xpreprocessor", "-include", "-Xpreprocessor",
                      "lwipopts.h"])
        for options in forwarded:
            with self.subTest(options=options), self.assertRaises(ValueError):
                self.private_input(["-I", port, *options],
                                   composition_includes=(port,))

    def test_nested_vendor_paths_are_sdk_private(self):
        for path in (self.sdk / "components/services/log/vendors/include",
                     self.sdk / "io/include/vendors"):
            with self.subTest(path=path):
                self.assertTrue(self.private_input(["-I", path]))

    def test_unmodeled_frontend_and_shell_forwarders_fail_closed(self):
        for args in (["cc", "-Xclang", "-internal-isystem", "-Xclang",
                      str(self.private)],
                     ["cc", "-internal-externc-isystem", str(self.private)],
                     ["sh", "-c", "cc -I" + shlex.quote(str(self.private))],
                     ["env", "sh", "-c", "cc -I" + shlex.quote(str(self.private))],
                     ["CPATH=" + str(self.private), "cc", "-c", "main.c"]):
            with self.subTest(arguments=args):
                entry = {"file": str(self.build / "main.c"),
                         "directory": str(self.build), "arguments": args}
                with self.assertRaises(ValueError):
                    self.consumer.private_compile_inputs(entry, self.sdk)

    def test_unexpanded_or_missing_command_text_fails_closed(self):
        for command in (None, [], "", "cc -I$NEXUS_SDK/soc/private -c main.c",
                        "cc -I`echo private` -c main.c", "cc -c main.c && other"):
            with self.subTest(command=command):
                for arguments in ({}, {"arguments": None}):
                    entry = {"file": str(self.build / "main.c"),
                             "directory": str(self.build), "command": command,
                             **arguments}
                    with self.assertRaises(ValueError):
                        self.consumer.private_compile_inputs(entry, self.sdk)

    def test_uninspectable_inputs_fail_closed(self):
        for args in (["-I"], ["-isystem"], ["-D"], ["-Xpreprocessor"],
                     ["@opaque-options.rsp"], ["-c", "@opaque-options.rsp"],
                     ["-Wp,@opaque-options.rsp"],
                     ["-isystem=$SYSROOT/private"],
                     ["-iprefix", str(self.sdk)], ["-iwithprefixbefore", "private"],
                     ["--sysroot=" + str(self.sdk)], ["-isysroot", str(self.sdk)]):
            with self.subTest(args=args):
                entry = {"file": str(self.build / "main.c"),
                         "directory": str(self.build), "arguments": ["cc", *args]}
                with self.assertRaises(ValueError):
                    self.consumer.private_compile_inputs(entry, self.sdk)


class SDKVerificationCallTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.root = Path(self.temporary.name)
        self.prefix = self.root / "prefix"
        self.source = self.prefix / "share/nexus/src"
        self.package = self.prefix / "lib/cmake/Nexus"
        self.package.mkdir(parents=True)
        (self.source / "cmake/package").mkdir(parents=True)
        (self.source / "cmake/platform").mkdir(parents=True)
        for name in ("cmake/Nexus.cmake", "cmake/platform/Firmware.cmake",
                     "cmake/platform/Runtime.cmake", "cmake/platform/Configure.cmake",
                     "cmake/platform/TargetPolicy.cmake",
                     "os/freertos/secure/Integration.cmake"):
            target = self.source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        (self.source / ".nexus-source-sdk.json").write_text(json.dumps(
            {"source_revision": "fixture", "publishable": True, "backend": "baremetal"}) + "\n")
        (self.source / "payload").write_text("approved")
        (self.source / "cmake/package/package_source_sdk.py").write_text(
            "import json,sys\nfrom pathlib import Path\n"
            "root=Path(sys.argv[2])\n"
            "count=root.parent/'count'\n"
            "count.write_text(str(int(count.read_text())+1) if count.exists() else '1')\n"
            "if (root/'payload').read_text() != 'approved':\n"
            "    sys.exit('actual payload changed')\n"
            "print((root/'.nexus-source-sdk.json').read_text())\n")
        shutil.copyfile(ROOT / "cmake/platform/SDK.cmake",
                        self.source / "cmake/platform/SDK.cmake")
        (self.source / "cmake/platform/CMakeLists.txt").write_text(
            'add_library(nexus_config INTERFACE)\n'
            'add_library(Nexus::Config ALIAS nexus_config)\n'
            'set_target_properties(nexus_config PROPERTIES NEXUS_SOURCE_DIR '
            '"${NEXUS_SOURCE_DIR}")\n')
        template = (ROOT / "cmake/package/NexusConfig.cmake.in").read_text()
        (self.package / "NexusConfig.cmake").write_text(
            template.replace("@NEXUS_SDK_VERSION@", "1.0.0"))

    def tearDown(self):
        self.temporary.cleanup()

    def configure(self, extra="", *, components="", before=""):
        (self.root / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\n'
            'project(verify_call NONE)\n'
            f'set(Python3_EXECUTABLE "{Path(sys.executable).as_posix()}")\n'
            f'set(Nexus_DIR "{self.package.as_posix()}")\n' + before +
            f'find_package(Nexus CONFIG REQUIRED {components})\n' + extra)
        return subprocess.run([shutil.which("cmake"), "-S", str(self.root),
                               "-B", str(self.root / "build"), "-G", "Ninja"],
                              capture_output=True, text=True, timeout=30,
                              check=False)

    def direct_configure(self, before="", after=""):
        (self.root / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\n'
            'project(direct_sdk_scope NONE)\n'
            f'set(Python3_EXECUTABLE "{sys.executable}")\n'
            f'set(NEXUS_SOURCE_DIR "{self.source}")\n' + before +
            f'include("{self.source}/cmake/platform/SDK.cmake")\n' + after)
        return subprocess.run([shutil.which("cmake"), "-S", str(self.root),
                               "-B", str(self.root / "direct-build"), "-G", "Ninja"],
                              capture_output=True, text=True, timeout=30,
                              check=False)

    def test_direct_entry_publishes_the_actually_verified_sdk_source(self):
        result = self.direct_configure(after=(
            'get_property(source GLOBAL PROPERTY NEXUS_SOURCE_SDK_SOURCE)\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/verified-source.txt" "${source}")\n'))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "direct-build/verified-source.txt").read_text(),
                         str(self.source))
        self.assertEqual((self.source.parent / "count").read_text(), "1")

    def test_direct_entry_without_manifest_never_claims_sdk_scope(self):
        (self.source / ".nexus-source-sdk.json").unlink()
        result = self.direct_configure(after=(
            'get_property(source GLOBAL PROPERTY NEXUS_SOURCE_SDK_SOURCE)\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/verified-source.txt" "${source}")\n'))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "direct-build/verified-source.txt").read_text(), "")
        self.assertFalse((self.source.parent / "count").exists())

    def test_direct_entry_rejects_conflicting_previously_admitted_sdk(self):
        result = self.direct_configure(before=(
            f'set_property(GLOBAL PROPERTY NEXUS_SOURCE_SDK_SOURCE "{self.root}/other-sdk")\n'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("only one resolved Nexus source SDK", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "1")

    def test_direct_entry_still_rejects_modified_payload_before_scope_publication(self):
        (self.source / "payload").write_text("changed")
        result = self.direct_configure(after=(
            'file(WRITE "${CMAKE_BINARY_DIR}/after-admission.txt" "unexpected")\n'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("actual payload changed", result.stdout + result.stderr)
        self.assertFalse((self.root / "direct-build/after-admission.txt").exists())
        self.assertEqual((self.source.parent / "count").read_text(), "1")

    def test_direct_entry_rechecks_after_previous_include(self):
        result = self.direct_configure(after=(
            f'file(WRITE "{self.source}/payload" "changed")\n'
            f'include("{self.source}/cmake/platform/SDK.cmake")\n'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("actual payload changed", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "2")

    def test_dangling_manifest_is_rejected_as_an_incomplete_sdk(self):
        marker = self.source / ".nexus-source-sdk.json"
        marker.unlink()
        marker.symlink_to("missing-manifest")
        result = self.direct_configure()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Source SDK identity failed", result.stdout + result.stderr)

    def test_cache_and_parent_variables_cannot_claim_private_entry(self):
        (self.source / "payload").write_text("changed")
        result = self.direct_configure(before=(
            f'set(_sdk_entry "{self.source}/cmake/package/platform" CACHE PATH "")\n'
            f'set(CMAKE_CURRENT_SOURCE_DIR "{self.source}/cmake/package/platform")\n'
            f'set(CMAKE_PARENT_LIST_FILE "{self.source}/CMakeLists.txt")\n'
            'set(NEXUS_SOURCE_SDK_VERIFIED TRUE CACHE BOOL "")\n'))
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("actual payload changed", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "1")

    def test_discovery_verifies_without_creating_assembly_targets(self):
        result = self.configure(
            'if(TARGET Nexus::Config)\n'
            'message(FATAL_ERROR "Discovery created assembly")\nendif()\n')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "1")

    def test_repeated_find_and_later_sdk_include_each_verify_again(self):
        result = self.configure(
            'find_package(Nexus CONFIG REQUIRED)\n'
            f'set(NEXUS_SOURCE_DIR "{self.source}")\n'
            f'include("{self.source}/cmake/platform/SDK.cmake")\n')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "3")

    def test_hosted_sdk_does_not_advertise_a_standalone_runtime(self):
        (self.source / ".nexus-source-sdk.json").write_text(json.dumps(
            {"source_revision": "fixture", "publishable": True, "backend": "idf_freertos"}))
        shutil.copyfile(ROOT / "cmake/NexusConfig.cmake", self.source / "cmake/NexusConfig.cmake")
        metadata = self.source / "tools/configure/metadata.py"
        metadata.parent.mkdir(parents=True)
        metadata.write_text("print('1.0.0')\n")
        for package in (self.package, self.source / "cmake"):
            before = f'set(Nexus_DIR "{package.as_posix()}")\n'
            with self.subTest(package=package, required=False):
                result = self.configure(
                    'if(Nexus_Runtime_FOUND)\nmessage(FATAL_ERROR "Unexpected Runtime")\nendif()\n',
                    before=before, components="OPTIONAL_COMPONENTS Runtime")
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            with self.subTest(package=package, required=True):
                result = self.configure(before=before, components="COMPONENTS Runtime")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("standalone Runtime", result.stdout + result.stderr)

    def test_modified_payload_rejected_by_next_find_even_same_manifest(self):
        result = self.configure(
            f'file(WRITE "{self.source}/payload" "changed")\n'
            'find_package(Nexus CONFIG REQUIRED)\n')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("actual payload changed", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "2")

    def test_runtime_admission_rechecks_changes_made_after_find(self):
        for name in ("cmake/platform/Runtime.cmake", "cmake/platform/Configure.cmake",
                     "os/freertos/secure/Integration.cmake"):
            target = self.source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        result = self.configure(
            f'file(WRITE "{self.source}/payload" "changed")\n'
            'nexus_add_runtime(ASSEMBLY runtime.toml)\n',
            components="COMPONENTS Runtime")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("actual payload changed", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "2")

    def test_platform_admission_rechecks_changes_made_after_find(self):
        result = self.configure(
            f'file(WRITE "{self.source}/payload" "changed")\n'
            'nexus_add_platform(ASSEMBLY assembly.toml)\n')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("actual payload changed", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "2")

    def test_explicit_platform_constructs_after_fresh_admission(self):
        result = self.configure(
            'nexus_add_platform(ASSEMBLY assembly.toml)\n'
            'if(NOT TARGET Nexus::Config)\n'
            'message(FATAL_ERROR "Explicit assembly missing")\nendif()\n')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "2")

    def test_second_prefix_is_verified_before_rejecting_mixed_sources(self):
        other = self.root / "second prefix"
        shutil.copytree(self.prefix, other)
        result = self.configure(
            f'set(Nexus_DIR "{other}/lib/cmake/Nexus")\n'
            'find_package(Nexus CONFIG REQUIRED)\n')
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("only one resolved Nexus source SDK", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "1")
        self.assertEqual((other / "share/nexus/count").read_text(), "1")

    def test_fixture_requires_explicit_permission_after_full_verification(self):
        (self.source / ".nexus-source-sdk.json").write_text(json.dumps(
            {"source_revision": "fixture", "publishable": False}) + "\n")
        result = self.configure()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("nonpublishable development fixture", result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "1")
        result = self.configure(before='set(NEXUS_ALLOW_SOURCE_SDK_FIXTURE ON)\n')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.source.parent / "count").read_text(), "2")


class SDKIncrementalConfigureTests(unittest.TestCase):
    """SDK admission stays fresh while unchanged Ninja trees retain their files."""

    def setUp(self):
        from tools.configure import sdk
        from tools.dev.presets import configure_if_needed
        self.temporary = tempfile.TemporaryDirectory(prefix="SDK hot tree ")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.source = self.root / "installed SDK"
        self.source.mkdir()
        (self.source / ".nexus-source-sdk.json").write_text("{}\n")
        (self.source / "payload").write_text("approved")
        self.build = self.root / "build"
        self.preset = {"binaryDir": str(self.build), "generator": "Ninja"}
        self.configure_if_needed = configure_if_needed
        self.sdk_api = sdk
        self.selection = {"snapshot_sha256": "first", "publishable": True}
        self.commands = []
        (self.root / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\n'
            'project(sdk_hot_tree NONE)\n'
            'file(APPEND "${CMAKE_BINARY_DIR}/configure-count" "one\\n")\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/generated.h" "/* generated */\\n")\n')

    def configure(self, options):
        self.commands.append(options)
        result = subprocess.run([shutil.which("cmake"), *options,
                                 "-S", str(self.root), "-B", str(self.build),
                                 "-G", "Ninja"], capture_output=True, text=True,
                                timeout=30, check=False)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.returncode

    def prepare(self, source=None):
        return self.configure_if_needed(self.root, self.preset, os.environ.copy(),
                                        self.configure, sdk=source or self.source)

    def test_unchanged_sdk_is_verified_without_rewriting_ninja_or_generated_files(self):
        with mock_patch.object(self.sdk_api, "verify", return_value=self.selection) as verify:
            self.assertEqual(self.prepare(), 0)
            paths = [self.build / name for name in
                     ("build.ninja", "CMakeCache.txt", "generated.h",
                      "configure-count", ".nexus-configure-state")]
            before = [(path.read_bytes(), path.stat().st_mtime_ns) for path in paths]
            self.assertEqual(self.prepare(), 0)
            self.assertEqual(verify.call_count, 2)
            self.assertEqual(verify.call_args.args, (self.source,))
        self.assertEqual(self.commands, [[]])
        self.assertEqual([(path.read_bytes(), path.stat().st_mtime_ns)
                          for path in paths], before)

    def test_failed_sdk_admission_cannot_reconfigure_or_replace_warm_state(self):
        with mock_patch.object(self.sdk_api, "verify", return_value=self.selection):
            self.assertEqual(self.prepare(), 0)
        stamp = self.build / ".nexus-configure-state"
        before = stamp.read_bytes(), stamp.stat().st_mtime_ns
        with mock_patch.object(self.sdk_api, "verify", side_effect=ValueError("changed payload")):
            with self.assertRaisesRegex(ValueError, "changed payload"):
                self.prepare()
        self.assertEqual(self.commands, [[]])
        self.assertEqual((stamp.read_bytes(), stamp.stat().st_mtime_ns), before)

    def test_changed_verified_snapshot_or_sdk_path_reconfigures_fresh(self):
        with mock_patch.object(self.sdk_api, "verify", return_value=self.selection):
            self.assertEqual(self.prepare(), 0)
            self.selection["snapshot_sha256"] = "second"
            self.assertEqual(self.prepare(), 0)
            other = self.root / "another SDK"
            shutil.copytree(self.source, other)
            self.assertEqual(self.prepare(other), 0)
        self.assertEqual(self.commands, [[], ["--fresh"], ["--fresh"]])

    def test_dangling_sdk_marker_is_rejected_before_initial_configure(self):
        marker = self.source / ".nexus-source-sdk.json"
        marker.unlink()
        marker.symlink_to("missing-manifest")
        with self.assertRaises(ValueError):
            self.prepare()
        self.assertEqual(self.commands, [])



class SDKConsumerOutputAdmissionTests(unittest.TestCase):
    """Reject invalid roots before deleting SDK bytes or publishing reports."""

    def setUp(self):
        specification = importlib.util.spec_from_file_location(
            "nexus_consumer_output_admission",
            ROOT / "cmake/package/verify_consumers.py")
        self.consumer = importlib.util.module_from_spec(specification)
        specification.loader.exec_module(self.consumer)

    def snapshot(self, root):
        return {path.relative_to(root).as_posix():
                ("symlink", str(path.readlink())) if path.is_symlink() else
                ("file", path.read_bytes())
                for path in root.rglob("*")
                if path.is_symlink() or path.is_file()}

    def fixture(self, root):
        prefix = root / "SDK prefix"
        sdk = prefix / "share/nexus/src"
        sdk.mkdir(parents=True)
        (sdk / "payload").write_bytes(b"preserve exact SDK bytes\x00\xff")
        (sdk / ".nexus-source-sdk.json").write_text(
            '{"source_revision":"fixture","publishable":true}\n')
        return prefix

    def reject_unchanged(self, root, prefix, output):
        before = self.snapshot(root)
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors):
            result = self.consumer.main([
                "--prefix", str(prefix), "--output", str(output)])
        self.assertEqual(result, 1)
        self.assertEqual(self.snapshot(root), before,
                         "invalid output admission changed retained SDK bytes")
        self.assertIn("canonical and disjoint", errors.getvalue())

    def test_owned_ancestor_equal_and_nested_output_preserve_sdk(self):
        for relation in ("ancestor", "equal", "nested"):
            with self.subTest(relation=relation), tempfile.TemporaryDirectory(
                    prefix="SDK output containment ") as temporary:
                root = Path(temporary)
                prefix = self.fixture(root)
                output = {"ancestor": root, "equal": prefix,
                          "nested": prefix / "results"}[relation]
                output.mkdir(exist_ok=True)
                (output / ".nexus-sdk-consumer-check").write_text(
                    "owned SDK consumer verification\n")
                self.reject_unchanged(root, prefix, output)

    def test_output_alias_cannot_write_report_into_owned_ancestor(self):
        with tempfile.TemporaryDirectory(prefix="SDK output alias ") as temporary:
            root = Path(temporary)
            prefix = self.fixture(root)
            (root / ".nexus-sdk-consumer-check").write_text(
                "owned SDK consumer verification\n")
            output = root / "aliased output"
            output.symlink_to(root, target_is_directory=True)
            self.reject_unchanged(root, prefix, output)

    def test_prefix_alias_cannot_replace_a_preexisting_output_report(self):
        with tempfile.TemporaryDirectory(prefix="SDK prefix alias ") as temporary:
            root = Path(temporary)
            prefix = self.fixture(root)
            alias = root / "aliased SDK"
            alias.symlink_to(prefix, target_is_directory=True)
            output = root / "consumer results"
            output.mkdir()
            (output / ".nexus-sdk-consumer-check").write_text(
                "owned SDK consumer verification\n")
            (output / "verification.json").write_bytes(b"retained prior failure\n")
            self.reject_unchanged(root, alias, output)


class SDKConsumerParallelTests(unittest.TestCase):
    """Real CLI and templates; external CMake/SDK processes are test doubles."""

    SELECTED_INPUTS = (
        ("f407 frames", "f407zg-eth-frames", "ethernet-frames"),
        ("native time pair", "native-time-pair", "native-time-pair"),
        ("native time empty", "native-time-empty", "native-time-empty"),
        ("f407 i2s2 slave tx", "sky-i2s2-slave-tx", "f407-i2s2-slave-tx"),
    )
    CANONICAL_ASSEMBLIES = frozenset({"sky-i2s2-slave-tx"})

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="SDK CLI budgets ")
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.prefix = self.directory / "prefix with spaces"
        self.output = self.directory / "consumer results with spaces"
        self.sdk = self.prefix / "share/nexus/src"
        policy = self.sdk / "dependencies/platform-compatibility.json"
        policy.parent.mkdir(parents=True)
        shutil.copyfile(ROOT / "dependencies/platform-compatibility.json", policy)
        (self.sdk / ".nexus-source-sdk.json").write_text(json.dumps({
            "publishable": True, "source_dirty": False,
            "source_revision": "a" * 40, "source_tree": "b" * 40}))
        verification = self.sdk / "cmake/package/verification/io_evolution"
        verification.mkdir(parents=True)
        for _, stem, smoke in self.SELECTED_INPUTS:
            relative = (Path("tools/configure/assemblies") if
                        stem in self.CANONICAL_ASSEMBLIES else
                        Path("cmake/package/verification/io_evolution"))
            relative /= stem + ".toml"
            target = self.sdk / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / relative, target)
            consumer = (Path("cmake/package/verification/io_evolution/consumers")
                        / (smoke + ".c"))
            (self.sdk / consumer).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / consumer, self.sdk / consumer)
        from tools.maintenance.consumer_profiles import (
            SERVICE_CONSUMERS, service_directory)
        directories = {service_directory(ROOT, profile).relative_to(ROOT)
                       for profile in SERVICE_CONSUMERS}
        for relative in sorted(directories):
            shutil.copytree(ROOT / relative, self.sdk / relative)
        crc = Path("tests/integration/assemblies/crc_assembly/consumer.c")
        (self.sdk / crc).parent.mkdir(parents=True)
        shutil.copyfile(ROOT / crc, self.sdk / crc)
        specification = importlib.util.spec_from_file_location(
            "nexus_consumer_parallel_contract",
            ROOT / "cmake/package/verify_consumers.py")
        self.consumer = importlib.util.module_from_spec(specification)
        specification.loader.exec_module(self.consumer)
        controls = Path('tests/support/native/include')
        shutil.copytree(ROOT / controls, self.sdk / controls)
        identity_path = self.sdk / '.nexus-source-sdk.json'
        identity = json.loads(identity_path.read_text())
        identity.update(profile={'packages': ['stm32f4'], 'host_support': True}, files_sha256={
            path.relative_to(self.sdk).as_posix(): file_identity(path)['sha256']
            for path in self.sdk.rglob('*') if path.is_file() and path != identity_path})
        identity_path.write_text(json.dumps(identity))
        self.commands = []
        self.failed_build = False
        self.failed_sdk = False
        self.selected_fault = None

    def test_external_port_compiles_new_helper_without_name_registry(self):
        source = self.directory / "fresh helper source"
        source.mkdir()
        (source / "main.c").write_text("int main(void) { return 0; }\n")
        helper = source / "new_protocol_helper.c"
        helper.write_text("void new_protocol_helper(void) {}\n")
        build = self.directory / "fresh helper build"
        self.external_process(["cmake", "-S", str(source), "-B", str(build)])
        commands = json.loads((build / "compile_commands.json").read_text())
        self.assertEqual({Path(entry["file"]) for entry in commands},
                         {source / "main.c", helper})

    def storage_composition_fixture(self, name, *, checkout_port=False):
        profile = next(item for item in self.consumer.SERVICE_CONSUMERS
                       if item.name == name)
        output = self.directory / profile.domain
        output.mkdir()
        source, build, command = self.consumer.prepare_service_consumer(
            self.prefix, output, profile, self.external_process,
            expected_revision="a" * 40, fixture=True)
        self.external_process(command)
        port = (ROOT if checkout_port else self.sdk) / (
            "components/protocols/network/port")
        if not checkout_port:
            port.mkdir(parents=True, exist_ok=True)
        path = build / "compile_commands.json"
        rows = json.loads(path.read_text())
        for row in rows:
            if Path(row["file"]).is_relative_to(source):
                # The real Nexus::LwIPStorage compile row carries this exact
                # directory. The canonical common consumer owns its netif.
                row["arguments"][1:1] = ["-I", str(port)]
                row["command"] = shlex.join(row["arguments"])
        path.write_text(json.dumps(rows))
        return source, build, profile

    def test_canonical_common_services_admit_their_storage_composition(self):
        for name in ("native services", "f407 services"):
            with self.subTest(profile=name):
                source, build, profile = self.storage_composition_fixture(name)
                self.assertIn("Nexus::LwIPStorage",
                              (source / "CMakeLists.txt").read_text())
                report = self.consumer.check_service_image(
                    self.sdk, source, build, profile, self.external_process)
                self.assertEqual(report["status"], "passed")

    def test_storage_composition_does_not_admit_other_service_scenarios(self):
        source, build, profile = self.storage_composition_fixture("native tmp117")
        with self.assertRaisesRegex(ValueError, "private inputs leaked"):
            self.consumer.check_service_image(
                self.sdk, source, build, profile, self.external_process)

    def test_canonical_storage_composition_rejects_checkout_port_pollution(self):
        source, build, profile = self.storage_composition_fixture(
            "native services", checkout_port=True)
        with self.assertRaisesRegex(ValueError, "private inputs leaked"):
            self.consumer.check_service_image(
                self.sdk, source, build, profile, self.external_process)

    def test_storage_composition_still_requires_canonical_consumer_bytes(self):
        source, build, profile = self.storage_composition_fixture(
            "native services")
        main = source / "main.c"
        main.write_bytes(main.read_bytes() + b"\n/* altered composition */\n")
        with self.assertRaisesRegex(ValueError, "canonical scenario"):
            self.consumer.check_service_image(
                self.sdk, source, build, profile, self.external_process)

    def external_process(self, command, **options):
        command = [str(argument) for argument in command]
        self.commands.append(command)
        code = 0
        stdout = "external fixture\n"
        if command[0] == "cmake" and "-S" in command:
            source = Path(command[command.index("-S") + 1])
            build = Path(command[command.index("-B") + 1])
            build.mkdir(parents=True)
            (build / "resolved-sdk.txt").write_text(str(self.sdk))
            # Model the external compiler port independently of the verifier's
            # canonical-source helper. New scenario C helpers need no second
            # filename registry in this fixture.
            products = sorted(source.rglob("*.c"))
            if (source / "main.cpp").is_file():
                products.append(source / "main.cpp")
            rows = [{"file": str(path), "directory": str(build),
                     "arguments": ["cc", "-c", str(path)],
                     "command": "cc -c " + shlex.quote(str(path))}
                    for path in products]
            if self.selected_fault == "public_chip_include":
                public = self.sdk / "soc/stm32/stm32f4/include"
                (public / "nexus/soc").mkdir(parents=True, exist_ok=True)
                (public.parent / "CMakeLists.txt").write_text("# Public SoC API.\n")
                for row in rows:
                    row["arguments"].insert(1, "-I" + str(public))
                    row["command"] = shlex.join(row["arguments"])
            (build / "compile_commands.json").write_text(json.dumps(rows))
            service = next((profile for profile in self.consumer.SERVICE_CONSUMERS
                            if source.name == profile.name + " source"), None)
            base = source.name in {"native source", "stm32 source"}
            config = build / ("nexus/generated" if base or service is not None else
                              "configuration")
            config.mkdir(parents=True)
            (config / "bindings.c").write_text("/* external CMake fixture */")
            (config / "resolved.json").write_text("{}")
            (build / "resolved-config.txt").write_text(str(config))
            binary = build / "bin"
            binary.mkdir()
            for name in ("installed_c", "installed_cpp", "installed_selected"):
                (binary / (name + ".resources.json")).write_text(
                    '{"status":"passed"}')
                (binary / (name + ".elf")).write_bytes(b"test double")
            if base:
                for target in ("installed_c", "installed_cpp"):
                    if source.name == "native source":
                        (binary / target).write_text("native " + target)
                        continue
                    elf = binary / (target + ".elf")
                    elf.write_text("firmware " + target)
                    for suffix in (".bin", ".map"):
                        (binary / (target + suffix)).write_text(target + suffix)
                    budget = {"status": "passed", "violations": [],
                              "elf": file_identity(elf),
                              "resolved": file_identity(config / "resolved.json")}
                    if self.selected_fault == "wrong_base_budget":
                        budget["elf"]["sha256"] = "0" * 64
                    (binary / (target + ".resources.json")).write_text(
                        json.dumps(budget))
                if self.selected_fault == "missing_base":
                    (binary / "installed_cpp").unlink()
                if self.selected_fault == "missing_base_compile":
                    (build / "compile_commands.json").write_text("[]")
            assembly_arg = next((arg.split("=", 1)[1] for arg in command
                                 if arg.startswith("-DNEXUS_ASSEMBLY_FILE=")), None)
            native = (source.name.startswith("selected ") and assembly_arg is not None
                      and tomllib.loads(Path(assembly_arg).read_text())["backend"] == "native")
            if native:
                authored = tomllib.loads(Path(assembly_arg).read_text())
                controllers = []
                for kind in ("rtc", "lptim"):
                    for name, item in authored.get(kind, {}).items():
                        controller = {"kind": kind, "id": name, "mode": item["mode"]}
                        if kind == "lptim":
                            controller["tick_hz"] = item["tick_hz"]
                        controllers.append(controller)
                (config / "resolved.json").write_text(json.dumps({
                    "backend": "native", "soc_family": "native",
                    "cpu": {"arch": "native"}, "controllers": controllers}))
                # Minimal ELF64 format input; the external invocation below is
                # a process test double, never a claim to execute these bytes.
                header = bytearray(64)
                header[:6] = b"\x7fELF\x02\x01"
                header[18:20] = (62).to_bytes(2, "little")
                (binary / "installed_selected").write_bytes(header)
                rows.append({"file": str(config / "bindings.c"),
                             "directory": str(build),
                             "arguments": ["cc", "-c", str(config / "bindings.c")],
                             "command": "cc -c " + shlex.quote(str(config / "bindings.c"))})
                if self.selected_fault == 'native_model_include':
                    for row in rows:
                        if Path(row['file']).parent == source:
                            row['arguments'].insert(1, '-I' + str(
                                self.sdk / 'tests/support/native/include'))
                            row['command'] = shlex.join(row['arguments'])
                if self.selected_fault == "native_private_include":
                    rows[0]["arguments"].insert(1, "-I" + str(self.sdk / "tests/support/native/drivers"))
                    rows[0]["command"] = shlex.join(rows[0]["arguments"])
                (build / "compile_commands.json").write_text(json.dumps(rows))
                # Native owns no ARM byproducts. Their absence is asserted by
                # the full-matrix oracle after the real verifier returns.
                for name in ("installed_selected.elf", "installed_selected.resources.json"):
                    (binary / name).unlink()
            elif source.name.startswith("selected "):
                def identity(path):
                    return {"path": str(path), "size": path.stat().st_size,
                            "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
                image = binary / "installed_selected.elf"
                for suffix in ("bin", "map"):
                    (binary / ("installed_selected." + suffix)).write_text(
                        "external build artifact " + suffix)
                resources = {"status": "passed", "elf": identity(image),
                             "resolved": identity(config / "resolved.json")}
                if self.selected_fault == "resource_identity":
                    resources["elf"]["sha256"] = "f" * 64
                (binary / "installed_selected.resources.json").write_text(
                    json.dumps(resources))
                if self.selected_fault == "missing_bin":
                    (binary / "installed_selected.bin").unlink()
                if self.selected_fault == "private_include":
                    (build / "compile_commands.json").write_text(json.dumps([
                        {"file": str(source / "main.c"),
                         "directory": str(build),
                         "arguments": ["cc", "-I",
                             str(self.sdk / "soc/stm32/stm32f4"),
                             "-c", str(source / "main.c")],
                         "command": shlex.join(["cc", "-I",
                             str(self.sdk / "soc/stm32/stm32f4"),
                             "-c", str(source / "main.c")])},
                        {"file": str(source / "private_headers.c"),
                         "directory": str(build),
                         "command": "cc -c " + shlex.quote(
                             str(source / "private_headers.c"))}]))
            if service is not None:
                family = "stm32f4" if service.arm else "native"
                cpu = {"arch": "cortex-m4" if service.arm else "native"}
                if service.scenario != "common_services" and service.arm:
                    cpu.update(float_abi="hard", fpu="fpv4-sp-d16")
                resolved = {
                    "backend": tomllib.loads(Path(assembly_arg).read_text())["backend"],
                    "soc_family": family, "cpu": cpu,
                    "enum_abi": "short-enums" if service.arm else "native-int",
                    "controllers": []}
                if service.scenario.startswith("f4_"):
                    authored = tomllib.loads(Path(assembly_arg).read_text())
                    board = source / authored["board_package"] / "board.json"
                    resolved["part"] = json.loads(board.read_text())["soc"]
                    if self.selected_fault == "family_part":
                        resolved["part"] = "STM32F407ZGT6"
                (config / "resolved.json").write_text(json.dumps(resolved))
                rows.append({"file": str(config / "bindings.c"),
                             "directory": str(build),
                             "arguments": ["cc", "-c", str(config / "bindings.c")]})
                if service.scenario != "common_services":
                    flags = ["-std=c11"]
                    if service.arm:
                        flags += ["-mcpu=cortex-m4", "-mthumb",
                                  "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard",
                                  "-fshort-enums"]
                    for row in rows:
                        row["arguments"][1:1] = flags
                        row["command"] = shlex.join(row["arguments"])
                (build / "compile_commands.json").write_text(json.dumps(rows))
                header = bytearray(64)
                header[:6] = (b"\x7fELF\x01\x01" if service.arm else
                              b"\x7fELF\x02\x01")
                header[18:20] = (40 if service.arm else 62).to_bytes(2, "little")
                image = binary / ("installed_services" +
                                  (".elf" if service.arm else ""))
                image.write_bytes(header)
                if service.arm:
                    def identity(path):
                        return {"path": str(path), "size": path.stat().st_size,
                                "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
                    for suffix in ("bin", "map"):
                        (binary / ("installed_services." + suffix)).write_text(
                            "external service artifact " + suffix)
                    (binary / "installed_services.resources.json").write_text(
                        json.dumps({"status": "passed", "violations": [],
                                    "elf": identity(image),
                                    "resolved": identity(config / "resolved.json")}))
        elif command[0] == "cmake" and "--build" in command:
            code = 42 if self.failed_build else 0
            if (Path(command[2]).name.startswith("selected ") and
                    self.selected_fault == "build"):
                code = 43
            if (" frames " in Path(command[2]).name and
                    self.selected_fault == "frames_build"):
                code = 46
        elif command[0] in ("nm", "arm-none-eabi-nm"):
            build = Path(command[-1]).parents[1]
            if any(build.name == item.name + " build"
                   for item in self.consumer.SERVICE_CONSUMERS):
                profile = next(item for item in self.consumer.SERVICE_CONSUMERS
                               if build.name == item.name + " build")
                symbols = self.consumer.service_symbols(profile)
                stdout = "".join(name + " T 1000 10\n"
                                 for name in sorted(symbols))
                return subprocess.CompletedProcess(command, code, stdout, "")
            profile = "empty" if "native time empty" in build.name else "pair"
            if profile == "pair":
                stdout = ("nx_native_rtc_ops D 2000 30\n"
                          "nx_native_lptim_ops D 2030 28\n"
                          "nx_native_time_clock_read t 1000 5\n"
                          "s_nx_native_time_clock d 2060 10\n"
                          "s_nx_port_calendar_a b 3000 40\n"
                          "s_nx_port_calendar_b b 3040 40\n"
                          "s_nx_port_counter_a b 3080 38\n"
                          "s_nx_port_counter_b b 30b8 38\n")
                if self.selected_fault == "native_missing_state":
                    stdout = "\n".join(line for line in stdout.splitlines()
                                         if not line.startswith("s_nx_port_counter_b "))
            else:
                stdout = ""
                extras = {
                    "empty_state": "s_nx_port_calendar_a b 3000 40\n",
                    "empty_ops": "nx_native_rtc_ops D 2000 30\n",
                    "empty_clock_face": "s_nx_native_time_clock d 2060 10\n",
                    "empty_clock_read": "nx_native_time_clock_read t 1000 5\n",
                }
                stdout = extras.get(self.selected_fault, stdout)
            if self.selected_fault == "native_nm":
                code = 50
        elif len(command) == 1 and Path(command[0]).name == "installed_selected":
            if self.selected_fault == "native_runtime":
                code = 49
        elif any(argument.endswith("retention.py") for argument in command):
            failed = ("selected " in command[command.index("--elf") + 1]
                      and self.selected_fault == "retention")
            failed = failed or (
                " frames " in command[command.index("--elf") + 1]
                and self.selected_fault == "frames_retention")
            report = {"status": "failed" if failed else "passed"}
            if ("selected " in command[command.index("--elf") + 1] or
                    Path(command[command.index("--elf") + 1]).name ==
                    "installed_services.elf"):
                path = Path(command[command.index("--elf") + 1])
                report["elf"] = {"path": str(path), "size": path.stat().st_size,
                                 "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
            if "--component-owner" in command:
                role = command[command.index("--component-owner") + 1]
                consumer = Path(command[command.index("--consumer") + 1])
                report.update(kind="linked_component_owner_retention",
                              owner_profile=role,
                              consumer={"path": str(consumer),
                                        "size": consumer.stat().st_size,
                                        "sha256": hashlib.sha256(
                                            consumer.read_bytes()).hexdigest()})
                if self.selected_fault == "owner_kind":
                    report["kind"] = "provider_method_retention"
                elif self.selected_fault == "owner_role":
                    report["owner_profile"] = "unreviewed-owner"
                elif self.selected_fault == "owner_consumer":
                    report["consumer"]["sha256"] = "0" * 64
            Path(command[command.index("--output") + 1]).write_text(json.dumps(report))
        elif any(argument.endswith("package_source_sdk.py")
                 for argument in command):
            code = 9 if self.failed_sdk else 0
        if self.selected_fault and self.selected_fault.startswith("selected:"):
            _, operation, label = self.selected_fault.split(":", 2)
            if operation == "build" and command[0] == "cmake" and "--build" in command:
                if Path(command[command.index("--build") + 1]).name == "selected " + label + " build":
                    code = 51
            if operation == "retention" and any(x.endswith("retention.py") for x in command):
                image = Path(command[command.index("--elf") + 1])
                if image.parents[1].name == "selected " + label + " build":
                    code = 52
        return subprocess.CompletedProcess(command, code, stdout, "")

    def execute(self, extra=()):
        with mock_patch.object(subprocess, "run",
                               side_effect=self.external_process), \
                mock_patch.object(maintained_process, "run",
                                  side_effect=self.external_run):
            status = self.consumer.main([
                "--prefix", str(self.prefix), "--output", str(self.output),
                *extra])
        report = json.loads((self.output / "verification.json").read_text())
        return status, report

    def external_run(self, command, **options):
        """Model only the external port, including its retained receipt shape."""
        started = time.time_ns()
        result = self.external_process(command)
        log = Path(options["log"])
        attempt = log.parent / (log.stem + ".attempts") / "external-fixture"
        attempt.mkdir(parents=True)
        def identity(name, text):
            path = attempt / name
            path.write_text(text)
            return {"path": str(path), "bytes": path.stat().st_size,
                    "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
        receipt = {"schema": 1, "command": [str(item) for item in command],
            "cwd": str(options["cwd"]), "stage": options.get("stage", "fixture"),
            "started_ns": started, "finished_ns": time.time_ns(),
            "duration_seconds": (time.time_ns() - started) / 1e9,
            "exit_code": result.returncode, "child_returncode": result.returncode,
            "outcome": "completed", "withdrawal_complete": True,
            "withdrawal_stable": True, "withdrawn_processes": [],
            "stdout": identity("stdout.txt", result.stdout),
            "stderr": identity("stderr.txt", result.stderr)}
        result.receipt_path = attempt / "receipt.json"
        result.receipt_path.write_text(json.dumps(receipt))
        log.write_text(result.stdout + result.stderr)
        return result

    def builds(self):
        return [command for command in self.commands
                if command[0] == "cmake" and "--build" in command]

    def assert_complete_matrix(self):
        builds = self.builds()
        expected = {"native", "stm32"}
        expected.update("selected " + name for name, _, _ in self.SELECTED_INPUTS)
        expected.update(item.name for item in self.consumer.SERVICE_CONSUMERS)
        self.assertEqual({Path(command[2]).name.removesuffix(" build")
                          for command in builds}, expected)
        self.assertEqual(len(builds), len(expected))
        self.assertEqual(sum(len(command) - command.index("--target") - 1
                             for command in builds), len(expected) + 2)
        configurations = [command for command in self.commands
                          if command[0] == "cmake" and "-S" in command]
        self.assertEqual(len(configurations), len(expected))
        for command in configurations:
            self.assertIn("-DNEXUS_EXPECTED_SOURCE_REVISION=" + "a" * 40,
                          command)
        retained = {"selected " + name for name, _, smoke in self.SELECTED_INPUTS
                    if not smoke.startswith("native-time-")}
        retained.update(item.name for item in self.consumer.SERVICE_CONSUMERS
                        if item.arm and item.scenario not in
                        {"image_window", "mcuboot_control", "common_components",
                         "smart_components", "foc_control", "motor_control"})
        commands = [command for command in self.commands
                    if any(arg.endswith("retention.py") for arg in command)]
        self.assertEqual({Path(command[command.index("--elf") + 1]).parents[1]
                          .name.removesuffix(" build") for command in commands},
                         retained)
        self.assertEqual(len(commands), len(retained))

    def test_explicit_command_timeout_bounds_every_consumer_process(self):
        with mock_patch.dict(os.environ, {"NEXUS_COMMAND_TIMEOUT": "301"}), \
                mock_patch.object(self, "external_run", wraps=self.external_run) as calls:
            status, report = self.execute(("--consumer", "native tmp117"))
        self.assertEqual(status, 0)
        self.assertTrue(report["commands"])
        self.assertEqual([call.kwargs["timeout"] for call in calls.call_args_list],
                         [301] * len(report["commands"]))

    def test_named_consumers_keep_plan_order_and_verify_sdk_after_use(self):
        status, report = self.execute(("--consumer", "f407 tmp117",
                                       "--consumer", "native tmp117"))
        self.assertEqual(status, 0)
        self.assertEqual(report["scope"], "selected-consumers")
        saved = self.output / "source-sdk-manifest.json"
        self.assertTrue(saved.is_file())
        self.assertEqual(saved.read_bytes(), (self.sdk / ".nexus-source-sdk.json").read_bytes())
        self.assertEqual(report["manifest"], file_identity(saved))
        self.assertEqual([item["name"] for item in report["consumers"]],
                         ["native tmp117", "f407 tmp117"])
        self.assertEqual(len(self.builds()), 2)
        self.assertIn("--verify", self.commands[0])
        self.assertIn("--verify", self.commands[-1])

    def test_base_consumers_capture_both_languages_and_their_own_inputs(self):
        status, report = self.execute(("--consumer", "native", "--consumer", "stm32"))
        self.assertEqual(status, 0, report)
        for row in report["consumers"]:
            build = self.output / (row["name"] + " build")
            self.assertIn("base_image", row)
            image = row["base_image"]
            for key, path in (("resolved", "nexus/generated/resolved.json"),
                              ("compile_commands", "compile_commands.json")):
                self.assertEqual(image["inputs"][key], file_identity(build / path))
            self.assertEqual(set(image["images"]), {"c", "cpp"})
            for lang, product in image["images"].items():
                target = "installed_" + lang
                suffix = "" if row["name"] == "native" else ".elf"
                self.assertEqual(product["elf"],
                                 file_identity(build / "bin" / (target + suffix)))

    def test_base_success_exit_does_not_cover_missing_or_wrong_products(self):
        for fault, name in (("wrong_base_budget", "stm32"),
                            ("missing_base", "native"),
                            ("missing_base_compile", "native")):
            with self.subTest(fault=fault):
                self.selected_fault = fault
                status, report = self.execute(("--consumer", name))
                self.assertNotEqual(status, 0)
                self.assertEqual(report["consumers"][0]["status"], "failed")

    def test_archive_cleanup_preserves_original_failure_and_blocks_success(self):
        manifest = self.sdk / ".nexus-source-sdk.json"
        identity = json.loads(manifest.read_bytes())
        manifest.write_text(json.dumps({**identity, "package_files_sha256": {}}))
        cleanup = tempfile.TemporaryDirectory.cleanup

        def fail_removal(directory):
            cleanup(directory)
            raise OSError("archive scratch removal failed")

        options = ("--archive", "--consumer", "native")
        for failed_build in (True, False):
            self.failed_build = failed_build
            with self.subTest(failed_build=failed_build), mock_patch.object(
                    tempfile.TemporaryDirectory, "cleanup", new=fail_removal):
                status, report = self.execute(options)
                self.assertNotEqual(status, 0)
                self.assertEqual(report["status"], "failed")
                self.assertEqual(report["first_failure"], report["failures"][0])
                self.assertEqual(report["error"], report["first_failure"]["error"])
                self.assertEqual(report["first_failure"]["exit_code"],
                                 42 if failed_build else None)
                self.assertIn("scratch removal failed", report["failures"][-1]["error"])
        status, report = self.execute(options)
        self.assertEqual(status, 0, report)
        self.assertNotIn("first_failure", report)

    def test_base_relocated_report_matches_the_exact_build_and_policy(self):
        from itertools import count
        from tools.maintenance import consumer_profiles as profiles

        manifest = self.sdk / ".nexus-source-sdk.json"
        sdk = json.loads(manifest.read_bytes())
        sdk["profile"]["packages"] = list(profiles.FULL_CONSUMER_PACKAGES)
        sdk["package_files_sha256"] = {}
        for arm in (True, False):
            assembly = profiles.base_assembly(arm)
            path = self.sdk / assembly
            path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / assembly, path)
            sdk["files_sha256"][assembly] = file_identity(path)["sha256"]
        manifest.write_text(json.dumps(sdk))
        plan = profiles.consumer_plan()[:2]
        with mock_patch.object(time, "time_ns", side_effect=count(1)), \
                mock_patch.object(self.consumer, "consumer_plan", return_value=plan), \
                mock_patch.object(profiles, "consumer_plan", return_value=plan):
            status, report = self.execute(("--archive", "--parallel", "1"))
            self.assertEqual(status, 0, report)
            self.assertEqual([row["scope"] for row in profiles.consumer_rows(report, sdk)],
                             ["native_executed", "arm_linked"])
            for index, row in enumerate(report["consumers"]):
                image = row["base_image"]
                wrong = image["images"]["cpp"]["elf"]
                with self.subTest(consumer=index), mock_patch.dict(
                        image["images"]["c"], elf=wrong), self.assertRaises(ValueError):
                    profiles.consumer_rows(report, sdk)
            self.assertEqual(report.get("consumer_policy"), profiles.CONSUMER_POLICY)
            report.pop("consumer_policy")
            with self.assertRaises(ValueError):
                profiles.consumer_rows(report, sdk)

    def test_component_only_images_keep_symbols_without_provider_retention(self):
        status, report = self.execute(("--consumer", "native smart components",
                                       "--consumer", "f407 smart components",
                                       "--parallel", "1"))
        self.assertEqual(status, 0, report)
        images = {item["name"]: item for item in report["service_images"]}
        for profile in self.consumer.SERVICE_CONSUMERS:
            if profile.scenario != "smart_components":
                continue
            image = images[profile.name]
            self.assertEqual(set(image["symbols"]),
                             self.consumer.service_symbols(profile))
            self.assertIsNone(image["retention"])
            self.assertEqual(image["runtime_executed"], not profile.arm)
            if profile.arm:
                self.assertIsNotNone(image["resources"])
                self.assertIn("elf", image["inputs"])
                self.assertFalse(any(image["forbidden_symbols"].values()))
        self.assertFalse(any(argument.endswith("retention.py")
                             for command in self.commands for argument in command))

    def test_component_only_profile_refuses_unplanned_hardware(self):
        profiles = [item for item in self.consumer.SERVICE_CONSUMERS
                    if item.scenario in {"common_components", "smart_components",
                                         "foc_control", "motor_control"}]
        self.assertEqual(len(profiles), 8)
        for profile in profiles:
            with self.subTest(name=profile.name):
                output = self.directory / profile.domain
                output.mkdir()
                source, build, command = self.consumer.prepare_service_consumer(
                    self.prefix, output, profile, self.external_process,
                    expected_revision="a" * 40, fixture=True)
                self.external_process(command)
                config = Path((build / "resolved-config.txt").read_text())
                resolved_path = config / "resolved.json"
                resolved = json.loads(resolved_path.read_text())
                resolved["controllers"] = [{"kind": "gpio", "id": "status"}]
                resolved_path.write_text(json.dumps(resolved))
                if profile.arm:
                    resources_path = build / "bin/installed_services.resources.json"
                    resources = json.loads(resources_path.read_text())
                    resources["resolved"] = file_identity(resolved_path)
                    resources_path.write_text(json.dumps(resources))
                with self.assertRaisesRegex(ValueError, "Unexpected controllers"):
                    self.consumer.check_service_image(
                        self.sdk, source, build, profile, self.external_process)

    def test_unknown_consumer_never_starts_external_commands(self):
        with self.assertRaisesRegex(ValueError, "Unknown SDK consumer"):
            self.consumer.select_consumers(self.consumer.consumer_plan(), ["absent"])
        self.assertFalse(self.commands)

    def test_changed_device_chooses_actual_native_and_arm_consumers(self):
        changed = "components/devices/tmp117/src/tmp117.c"
        status, report = self.execute(("--changed-path", changed))
        self.assertEqual(status, 0)
        self.assertEqual([item["name"] for item in report["consumers"]],
                         ["native tmp117", "f407 tmp117"])
        self.assertEqual(report["scope"], "selected-consumers")
        full, reason = self.consumer.consumers_for_changes(self.consumer.consumer_plan(),
                                                           [changed, "dependencies/sdk.lock.json"])
        self.assertEqual(full, self.consumer.consumer_plan())
        self.assertIn("dependencies/sdk.lock.json", reason)

    def test_device_public_abi_change_expands_to_complete_sdk(self):
        path = "components/devices/tmp117/include/nexus/components/tmp117.h"
        full, reason = self.consumer.consumers_for_changes(self.consumer.consumer_plan(), [path])
        self.assertEqual(full, self.consumer.consumer_plan())
        self.assertIn(path, reason)

    def test_verifier_uses_one_consumer_plan_without_a_copy(self):
        from tools.maintenance import consumer_profiles
        for name in ("BASE_CONSUMERS", "SELECTED_CONSUMERS",
                     "SERVICE_CONSUMERS", "consumer_name", "base_assembly",
                     "service_requires_retention"):
            self.assertIs(getattr(self.consumer, name), getattr(consumer_profiles, name))
        expected = {
            (name, ("tools/configure/assemblies/" if stem in
                    self.CANONICAL_ASSEMBLIES else
                    "cmake/package/verification/io_evolution/") + stem +
             ".toml", smoke)
            for name, stem, smoke in self.SELECTED_INPUTS}
        self.assertEqual(set(consumer_profiles.SELECTED_CONSUMERS), expected)
        self.assertEqual(len(consumer_profiles.SELECTED_CONSUMERS), len(expected))
        status, _ = self.execute(("--parallel", "1"))
        self.assertEqual(status, 0)
        self.assert_complete_matrix()

    def test_family_consumer_rejects_another_supported_exact_part(self):
        self.selected_fault = "family_part"
        status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 1)
        self.assertIn("another exact part", report["first_failure"]["error"])


    def test_selected_audio_smoke_uses_the_standard_platform_factory(self):
        label, stem, smoke = self.SELECTED_INPUTS[-1]
        assembly = "tools/configure/assemblies/" + stem + ".toml"
        directory = self.directory / smoke
        directory.mkdir()
        source, _, command = self.consumer.prepare_selected_consumer(
            self.prefix, directory, label, assembly, smoke,
            lambda argv: None, expected_revision="a" * 40)
        canonical = (self.sdk / "cmake/package/verification/io_evolution/consumers"
                     / (smoke + ".c"))
        self.assertEqual((source / "main.c").read_bytes(), canonical.read_bytes())
        project = (source / "CMakeLists.txt").read_text()
        self.assertNotIn("Nexus::F407I2S2SlaveTx", project)
        self.assertIn("drivers/audio/stm32f407_audio.h",
                      (source / "private_headers.c").read_text())
        self.assertIn("set(CMAKE_C_STANDARD 11)", project)
        self.assertIn("set(CMAKE_C_STANDARD_REQUIRED ON)", project)
        self.assertIn("set(CMAKE_C_EXTENSIONS OFF)", project)
        self.assertIn("-DNEXUS_ASSEMBLY_FILE=" + str(self.sdk / assembly), command)
        self.assertTrue(any("CMAKE_TOOLCHAIN_FILE" in arg for arg in command))


    def test_owner_report_cannot_claim_another_kind_role_or_source(self):
        for fault in ("owner_kind", "owner_role", "owner_consumer"):
            with self.subTest(fault=fault):
                self.selected_fault = fault
                with contextlib.redirect_stderr(io.StringIO()):
                    status, report = self.execute(("--parallel", "1"))
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")
                self.assertIn("retention identity", report["error"])


    def test_missing_each_canonical_input_is_terminal_without_directory_fallback(self):
        for stem in sorted(self.CANONICAL_ASSEMBLIES):
            with self.subTest(stem=stem):
                path = self.sdk / "tools/configure/assemblies" / (stem + ".toml")
                original = path.read_bytes()
                path.unlink()
                # A same-stem legacy-directory decoy must not replace it.
                decoy = self.sdk / "cmake/package/verification/io_evolution" / path.name
                decoy.write_bytes(original)
                with contextlib.redirect_stderr(io.StringIO()):
                    status, report = self.execute(("--parallel", "1"))
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")
                path.write_bytes(original)
                decoy.unlink()


    def test_sdk_relative_inputs_reject_alias_schema_and_symlink_before_output(self):
        relative = "cmake/package/verification/io_evolution/f407zg-eth-frames.toml"
        path = self.sdk / relative
        original = path.read_bytes()
        directory = self.directory / "invalid selected inputs"
        directory.mkdir()
        alias = path.with_name("alias.toml")
        alias.symlink_to(path)
        cases = [str(path), "./" + relative,
                 "cmake/package/verification/io_evolution/../io_evolution/f407zg-eth-frames.toml",
                 "cmake/package/verification/io_evolution/alias.toml"]
        for source in cases:
            with self.subTest(source=source), self.assertRaises(ValueError):
                self.consumer.prepare_selected_consumer(
                    self.prefix, directory, "invalid", source, "ethernet-frames",
                    lambda argv: None, expected_revision="a" * 40)
            self.assertFalse((directory / "selected invalid source").exists())
        for schema in ("1", "true", "2.0"):
            with self.subTest(schema=schema):
                path.write_bytes(original.replace(b"schema = 2",
                                                  ("schema = " + schema).encode()))
                with self.assertRaisesRegex(ValueError, "schema 2"):
                    self.consumer.prepare_selected_consumer(
                        self.prefix, directory, "invalid", relative,
                        "ethernet-frames", lambda argv: None,
                        expected_revision="a" * 40)
                self.assertFalse((directory / "selected invalid source").exists())
        path.write_bytes(original)

    def test_each_selected_mode_build_and_retention_failure_terminates_the_matrix(self):
        for label, _, smoke in self.SELECTED_INPUTS:
            operations = (("build", 51),) if smoke.startswith("native-time-") else (
                ("build", 51), ("retention", 52))
            for operation, exit_code in operations:
                with self.subTest(label=label, operation=operation):
                    self.selected_fault = "selected:" + operation + ":" + label
                    with contextlib.redirect_stderr(io.StringIO()):
                        status, report = self.execute(("--parallel", "1"))
                    self.assertEqual(status, 1)
                    self.assertEqual(report["status"], "failed")
                    self.assertNotIn(label, {row["name"] for row in report["selected_images"]})
                    self.assertEqual(report["commands"][-1]["exit_code"], exit_code)

    def test_explicit_one_bounds_every_build_without_reducing_the_matrix(self):
        with mock_patch.dict("os.environ", {"CMAKE_BUILD_PARALLEL_LEVEL": "99"}):
            status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 0)
        self.assertEqual(report["status"], "passed")
        self.assertEqual(report["physical_status"], "not_executed")
        self.assert_complete_matrix()
        self.assertEqual([command[command.index("--parallel") + 1]
                          for command in self.builds()],
                         ["1"] * len(self.consumer.consumer_plan()))

    def test_default_uses_two_consumers_with_one_job_per_build(self):
        with mock_patch.dict(os.environ):
            os.environ.pop("NEXUS_BUILD_JOBS", None)
            os.environ.pop("CMAKE_BUILD_PARALLEL_LEVEL", None)
            status, report = self.execute()
        self.assertEqual(status, 0)
        self.assertEqual(report["source_revision"], "a" * 40)
        self.assertEqual(report["source_tree"], "b" * 40)
        self.assert_complete_matrix()
        self.assertEqual([command[command.index("--parallel") + 1]
                          for command in self.builds()],
                         ["1"] * len(self.consumer.consumer_plan()))
        self.assertEqual(report["parallel_jobs"], 2)
        self.assertEqual(report["consumer_workers"], 2)

    def test_default_inherits_outer_job_allocation_without_reducing_matrix(self):
        with mock_patch.dict(os.environ, {"NEXUS_BUILD_JOBS": "1",
                                         "CMAKE_BUILD_PARALLEL_LEVEL": "9"}):
            status, report = self.execute()
        self.assertEqual(status, 0)
        self.assert_complete_matrix()
        self.assertEqual(report["parallel_jobs"], 1)
        self.assertEqual(report["consumer_workers"], 1)
        self.assertTrue(self.builds())
        self.assertEqual({command[command.index("--parallel") + 1]
                          for command in self.builds()}, {"1"})

    def test_default_rejects_invalid_outer_job_allocation_before_launch(self):
        with mock_patch.dict(os.environ, {"NEXUS_BUILD_JOBS": "0"}), \
                mock_patch.object(maintained_process, "run") as command, \
                contextlib.redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit) as failure:
                self.consumer.main(["--prefix", str(self.prefix),
                                    "--output", str(self.output)])
        self.assertEqual(failure.exception.code, 2)
        self.assertFalse(self.output.exists())
        command.assert_not_called()

    def test_positive_budget_bounds_consumers_without_nested_build_jobs(self):
        status, report = self.execute(("--parallel", "3"))
        self.assertEqual(status, 0)
        self.assert_complete_matrix()
        self.assertEqual([command[command.index("--parallel") + 1]
                          for command in self.builds()],
                         ["1"] * len(self.consumer.consumer_plan()))
        self.assertEqual(report["parallel_jobs"], 3)
        self.assertEqual(report["consumer_workers"], 3)

    def test_selected_inputs_and_public_smokes_come_only_from_installed_sdk(self):
        status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 0)
        configurations = [command for command in self.commands
                          if command[0] == "cmake" and "-S" in command and
                          Path(command[command.index("-S") + 1]).name.startswith("selected ")]
        self.assertEqual(len(configurations), len(self.SELECTED_INPUTS))
        expected = {stem: smoke for _, stem, smoke in self.SELECTED_INPUTS}
        inputs = set()
        for command in configurations:
            assembly = Path(next(argument.split("=", 1)[1] for argument in command
                                 if argument.startswith("-DNEXUS_ASSEMBLY_FILE=")))
            inputs.add(assembly.stem)
            relative = (Path("tools/configure/assemblies") if
                        assembly.stem in self.CANONICAL_ASSEMBLIES else
                        Path("cmake/package/verification/io_evolution"))
            self.assertEqual(assembly, self.sdk / relative / assembly.name)
            self.assertIn("-DNEXUS_BUILD_TESTS=OFF", command)
            self.assertIn("-DNEXUS_BUILD_WORKLOAD=OFF", command)
            self.assertFalse(any("ALLOW_SOURCE_SDK_FIXTURE" in arg for arg in command))
            source = Path(command[command.index("-S") + 1])
            canonical = (self.sdk / "cmake/package/verification/io_evolution/consumers"
                         / (expected[assembly.stem] + ".c"))
            self.assertEqual((source / "main.c").read_bytes(), canonical.read_bytes())
            native = assembly.stem.startswith("native-time-")
            self.assertEqual(any("CMAKE_TOOLCHAIN_FILE" in arg for arg in command),
                             not native)
            private = (source / "private_headers.c").read_text()
            for name in ("stm32f4xx.h", "private/stm32f407_provider.h",
                         "drivers/ethernet/stm32f407_eth_frames.h", "can_controller.h"):
                self.assertIn('__has_include("' + name + '")', private)
            self.assertNotIn(str(ROOT), (source / "CMakeLists.txt").read_text())
        self.assertEqual(inputs, set(expected))
        self.assertEqual(len(report["selected_images"]), len(expected))
        native_images = [item for item in report["selected_images"]
                         if item["name"].startswith("native time ")]
        self.assertEqual([item["selected_state_count"] for item in native_images], [4, 0])
        self.assertEqual([item["selected_state_bytes"] for item in native_images], [240, 0])
        for item in report["selected_images"]:
            if item["name"].startswith("native time "):
                self.assertEqual(item["status"], "passed")
                self.assertEqual(item["kind"], "native-time-host-observation")
                self.assertNotIn("artifacts", item)
                self.assertNotIn("resources", item)
                self.assertEqual(Path(item["elf"]["path"]).name, "installed_selected")
            else:
                self.assertEqual(set(item["artifacts"]), {"elf", "bin", "map"})

    def test_a_new_consumer_build_failure_is_terminal(self):
        self.selected_fault = "build"
        with contextlib.redirect_stderr(io.StringIO()):
            status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 1)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(len(self.builds()), 3)
        self.assertEqual(report["commands"][-1]["exit_code"], 43)

    def test_selected_retention_failure_is_terminal(self):
        self.selected_fault = "retention"
        with contextlib.redirect_stderr(io.StringIO()):
            status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 1)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(len(self.builds()), 3)
        self.assertIn("retention", report["error"])


    def test_selected_private_inputs_and_stale_resources_are_rejected(self):
        for fault in ("private_include", "resource_identity", "missing_bin"):
            with self.subTest(fault=fault):
                self.selected_fault = fault
                with contextlib.redirect_stderr(io.StringIO()):
                    status, report = self.execute(("--parallel", "1"))
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")


    def test_missing_installed_input_or_smoke_never_falls_back_to_checkout(self):
        inputs = []
        for _, stem, smoke in self.SELECTED_INPUTS:
            relative = (Path("tools/configure/assemblies") if
                        stem in self.CANONICAL_ASSEMBLIES else
                        Path("cmake/package/verification/io_evolution"))
            inputs += [self.sdk / relative / (stem + ".toml"),
                       self.sdk / "cmake/package/verification/io_evolution/consumers"
                       / (smoke + ".c")]
        for file in inputs:
            with self.subTest(relative=str(file.relative_to(self.sdk))):
                original = file.read_bytes()
                file.unlink()
                try:
                    with contextlib.redirect_stderr(io.StringIO()):
                        status, report = self.execute(("--parallel", "1"))
                    self.assertEqual(status, 1)
                    self.assertEqual(report["status"], "failed")
                finally:
                    file.write_bytes(original)


    def test_frames_failure_is_terminal_after_base_roots(self):
        for fault in ("frames_build", "frames_retention"):
            with self.subTest(fault=fault):
                self.selected_fault = fault
                before = len(self.builds())
                with contextlib.redirect_stderr(io.StringIO()):
                    status, report = self.execute(("--parallel", "1"))
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")
                self.assertEqual(len(self.builds()) - before, 3)
                if fault == "frames_build":
                    self.assertEqual(report["commands"][-1]["exit_code"], 46)
                else:
                    self.assertIn("retention", report["error"])





    def test_public_chip_exports_preserve_every_consumer_guard_and_root(self):
        self.selected_fault = "public_chip_include"
        status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 0, report)
        self.assertEqual(report["status"], "passed")
        self.assert_complete_matrix()

    def test_canonical_native_model_composition_preserves_full_sdk_plan(self):
        self.selected_fault = 'native_model_include'
        status, report = self.execute(('--parallel', '1'))
        self.assertEqual(status, 0, report)
        self.assert_complete_matrix()

    def test_only_selected_native_time_targets_link_model_controls(self):
        self.output.mkdir()
        for item in self.consumer.SELECTED_CONSUMERS:
            source, _, _ = self.consumer.prepare_selected_consumer(
                self.prefix, self.output, *item, self.external_process,
                expected_revision='a' * 40)
            self.assertEqual('Nexus::NativeModel' in
                             (source / 'CMakeLists.txt').read_text(),
                             item[2] in {'native-time-pair', 'native-time-empty'})

    def test_native_runtime_nm_private_state_and_missing_owner_fail_closed(self):
        for fault in ("native_runtime", "native_nm", "native_private_include",
                      "native_missing_state"):
            with self.subTest(fault=fault):
                self.selected_fault = fault
                before = len(self.builds())
                with contextlib.redirect_stderr(io.StringIO()):
                    status, report = self.execute(("--parallel", "1"))
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")
                self.assertEqual(len(self.builds()) - before, 4)
                self.assertEqual(len(report["selected_images"]), 1)
                self.assertEqual(Path(self.builds()[-1][2]).name,
                                 "selected native time pair build")
                if fault in ("native_runtime", "native_nm"):
                    self.assertEqual(report["commands"][-1]["exit_code"],
                                     49 if fault == "native_runtime" else 50)
                elif fault == "native_private_include":
                    self.assertEqual(
                        report["error"],
                        "Selected consumer private inputs leaked into product")
                else:
                    self.assertIn("Native", report["error"])

    def test_empty_native_state_ops_and_both_clock_objects_are_absent(self):
        for fault in ("empty_state", "empty_ops", "empty_clock_face", "empty_clock_read"):
            with self.subTest(fault=fault):
                self.selected_fault = fault
                before = len(self.builds())
                with contextlib.redirect_stderr(io.StringIO()):
                    status, report = self.execute(("--parallel", "1"))
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")
                self.assertEqual(len(self.builds()) - before, 5)
                self.assertEqual(len(report["selected_images"]), 2)
                self.assertEqual(Path(self.builds()[-1][2]).name,
                                 "selected native time empty build")
                self.assertIn("retention", report["error"])

    def test_shutdown_signals_join_and_publish_a_failed_report(self):
        from concurrent.futures import ThreadPoolExecutor
        actual_shutdown = ThreadPoolExecutor.shutdown
        for selected in (signal.SIGINT, signal.SIGTERM):
            with self.subTest(signal=selected):
                previous = {item: signal.getsignal(item)
                            for item in (signal.SIGINT, signal.SIGTERM)}
                delivered = []
                escaped = None
                def shutdown(executor, *arguments, **options):
                    delivered.append(selected)
                    try:
                        os.kill(os.getpid(), selected)
                    finally:
                        actual_shutdown(executor, *arguments, **options)
                try:
                    with mock_patch.object(ThreadPoolExecutor, "shutdown",
                                           shutdown):
                        try:
                            status, report = self.execute(("--parallel", "2"))
                        except KeyboardInterrupt as error:
                            escaped = error
                finally:
                    for signum, handler in previous.items():
                        signal.signal(signum, handler)
                self.assertEqual(delivered, [selected])
                self.assertIsNone(escaped,
                    "signal escaped while joining owned consumer workers")
                self.assertEqual(status, 1)
                self.assertEqual(report["status"], "failed")
                self.assertEqual(report["first_failure"]["exit_code"], 130)
                self.assertTrue(all(row["withdrawal_complete"]
                                    for row in report["commands"]))

    def test_invalid_budget_rejects_before_any_output_or_external_command(self):
        for value in ("0", "-1", "01", "+1", "1.5", "True", "", " 1"):
            with self.subTest(value=value), mock_patch.object(
                    subprocess, "run") as command, \
                    mock_patch.object(maintained_process, "run") as maintained:
                errors = io.StringIO()
                with contextlib.redirect_stderr(errors), self.assertRaises(
                        SystemExit) as failure:
                    self.consumer.main([
                        "--prefix", str(self.prefix), "--output", str(self.output),
                        "--parallel", value])
                self.assertEqual(failure.exception.code, 2)
                self.assertIn("positive integer", errors.getvalue())
                self.assertFalse(self.output.exists())
                command.assert_not_called()
                maintained.assert_not_called()

    def test_explicit_budget_preserves_a_real_subprocess_failure(self):
        self.failed_build = True
        with contextlib.redirect_stderr(io.StringIO()):
            status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 1)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(len(self.builds()), 1)
        self.assertEqual(report["commands"][-1]["exit_code"], 42)

    def test_explicit_budget_cannot_skip_sdk_verification(self):
        self.failed_sdk = True
        with contextlib.redirect_stderr(io.StringIO()):
            status, report = self.execute(("--parallel", "1"))
        self.assertEqual(status, 1)
        self.assertEqual(report["status"], "failed")
        self.assertEqual(self.builds(), [])
        self.assertEqual(report["commands"][-1]["exit_code"], 9)


class SDKConsumerWorkerPoolTests(unittest.TestCase):
    """Run real owned subprocesses behind the external CMake/SDK port."""

    SHIM = r'''
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import time

payload = json.loads(sys.argv[1])
command = payload['command']
workspace = Path(payload['workspace'])
root = Path(payload['root'])
sys.path.insert(0, str(root))

def event(phase):
    row = {'phase': phase, 'time_ns': time.monotonic_ns(), 'pid': os.getpid(),
           'argv': command, 'nexus_jobs': os.environ.get('NEXUS_BUILD_JOBS'),
           'cmake_jobs': os.environ.get('CMAKE_BUILD_PARALLEL_LEVEL')}
    descriptor = os.open(workspace / 'events.jsonl',
                         os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
    try:
        os.write(descriptor, (json.dumps(row) + '\n').encode())
    finally:
        os.close(descriptor)

def wait_for(predicate, timeout=3):
    deadline = time.monotonic() + timeout
    while not predicate():
        if time.monotonic() >= deadline:
            print('independent consumer did not reach rendezvous', flush=True)
            raise SystemExit(91)
        time.sleep(0.01)

event('start')
try:
    configure = command[0] == 'cmake' and '-S' in command
    label = Path(command[command.index('-S') + 1]).name if configure else ''
    mode = payload['mode']
    if mode == 'overlap' and configure:
        first = ('native source', 'stm32 source', 'selected f407 frames source')[:payload['jobs']]
        if label in first:
            (workspace / ('ready-' + label)).write_text(str(os.getpid()))
            wait_for(lambda: all((workspace / ('ready-' + name)).exists()
                                 for name in first))
    if mode == 'fail-peer' and configure:
        if label == 'native source':
            child = subprocess.Popen([sys.executable, '-c',
                'import os,sys,time;from pathlib import Path;'
                'Path(sys.argv[1]).write_text(str(os.getpid()));time.sleep(30)',
                str(workspace / 'grandchild.pid')])
            (workspace / 'blocked.pid').write_text(str(os.getpid()))
            pid = workspace / 'grandchild.pid'
            wait_for(lambda: pid.exists() and pid.read_text().isdigit())
            print('blocked consumer parent and grandchild', flush=True)
            # Cancellation may arrive immediately after the peer exits. Publish
            # readiness only once both PIDs and the expected log are visible.
            (workspace / 'blocked-ready').touch()
            time.sleep(30)
        elif label == 'stm32 source':
            wait_for(lambda: (workspace / 'blocked-ready').exists())
            print('actual peer failure 42', flush=True)
            raise SystemExit(42)
    if (mode == 'two-failures' and configure and
            label in ('native source', 'stm32 source')):
        raise SystemExit(42 if label == 'native source' else 43)
    if mode in ('timeout', 'interrupt') and configure and label == 'native source':
        (workspace / 'blocked.pid').write_text(str(os.getpid()))
        print('actual blocked command before ' + mode, flush=True)
        time.sleep(30)
    if (mode == 'validation' and
            any(item.endswith('retention.py') for item in command)):
        image = Path(command[command.index('--elf') + 1])
        if image.parents[1].name == 'selected f407 frames build':
            (workspace / 'validation-ready').write_text(str(os.getpid()))
            wait_for(lambda: (workspace / 'validation-release').exists(), 5)
    specification = importlib.util.spec_from_file_location(
        'external_sdk_fixture', root / 'tools/testing/sdk/test_sdk_verification_call.py')
    module = importlib.util.module_from_spec(specification)
    specification.loader.exec_module(module)
    fixture = module.SDKConsumerParallelTests()
    fixture.sdk = Path(payload['sdk'])
    fixture.commands = []
    fixture.failed_build = False
    fixture.failed_sdk = False
    fixture.selected_fault = payload.get('fault')
    consumer_specification = importlib.util.spec_from_file_location(
        'external_sdk_consumer', root / 'cmake/package/verify_consumers.py')
    fixture.consumer = importlib.util.module_from_spec(consumer_specification)
    consumer_specification.loader.exec_module(fixture.consumer)
    result = fixture.external_process(command)
    if mode == 'validation' and (workspace / 'validation-ready').exists():
        if any(item.endswith('retention.py') for item in command):
            image = Path(command[command.index('--elf') + 1])
            if image.parents[1].name == 'selected f407 frames build':
                Path(command[command.index('--output') + 1]).write_text(
                    json.dumps({'status': 'failed'}))
    print(result.stdout, end='', flush=True)
    print(result.stderr, end='', file=sys.stderr, flush=True)
    raise SystemExit(result.returncode)
finally:
    event('end')
'''

    def setUp(self):
        self.fixture = SDKConsumerParallelTests()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.directory = self.fixture.directory
        self.output = self.fixture.output
        self.shim = self.directory / 'external_sdk_process.py'
        self.shim.write_text(self.SHIM)
        self.lock = threading.Lock()

    def real_execute(self, *, mode='overlap', jobs=2, fault=None):
        completed_failures = threading.Barrier(2)
        def external(command, **options):
            command = [str(argument) for argument in command]
            with self.lock:
                index = len(self.fixture.commands)
                self.fixture.commands.append(command)
            log = options.get('log', self.directory / f'old-port-{index}.log')
            payload = {'command': command, 'root': str(ROOT),
                'sdk': str(self.fixture.sdk), 'workspace': str(self.directory),
                'mode': mode, 'jobs': jobs, 'fault': fault}
            actual = [sys.executable, str(self.shim), json.dumps(payload)]
            selected = (command[0] == 'cmake' and '-S' in command and
                Path(command[command.index('-S') + 1]).name == 'native source')
            if mode == 'launch' and selected:
                actual = [str(self.directory / 'missing-external-tool')]
            timeout = 0.2 if mode == 'timeout' and selected else 8
            result = ACTUAL_PROCESS_RUN(actual,
                cwd=options.get('cwd', ROOT),
                env=options.get('env', os.environ.copy()), log=log,
                timeout=timeout, stage=options.get('stage', 'external-sdk-fixture'),
                cancel_event=options.get('cancel_event'))
            if mode == 'two-failures' and result.returncode in (42, 43):
                completed_failures.wait(timeout=5)
            return result
        # Real processes exercise scheduling, cleanup and image retention.
        # The separate matrix tests already execute every consumer declaration.
        entries = self.fixture.consumer.consumer_plan()[:3]
        with mock_patch.object(subprocess, 'run',
                               side_effect=external), \
                mock_patch.object(maintained_process, 'run',
                                  side_effect=external), \
                mock_patch.object(self.fixture.consumer, 'consumer_plan',
                                  return_value=entries), \
                mock_patch.dict(os.environ, {'NEXUS_BUILD_JOBS': '99',
                    'CMAKE_BUILD_PARALLEL_LEVEL': '99'}), \
                contextlib.redirect_stderr(io.StringIO()):
            status = self.fixture.consumer.main([
                '--prefix', str(self.fixture.prefix), '--output', str(self.output),
                '--parallel', str(jobs)])
        return status, json.loads((self.output / 'verification.json').read_text())

    def events(self):
        return [json.loads(line) for line in
                (self.directory / 'events.jsonl').read_text().splitlines()]

    def assert_complete_execution(self, jobs):
        status, report = self.real_execute(jobs=jobs)
        self.assertEqual(status, 0, report)
        self.assertEqual({Path(command[2]).name for command in self.fixture.builds()},
                         {"native build", "stm32 build", "selected f407 frames build"})
        active, peak = set(), 0
        for event in sorted(self.events(), key=lambda row: row['time_ns']):
            self.assertEqual(event['nexus_jobs'], '1')
            self.assertEqual(event['cmake_jobs'], '1')
            if event['phase'] == 'start':
                active.add(event['pid'])
                peak = max(peak, len(active))
            else:
                active.remove(event['pid'])
            self.assertLessEqual(len(active), jobs)
        self.assertEqual(peak, jobs)
        self.assertEqual(active, set())
        self.assertEqual(report['status'], 'passed')
        self.assertEqual(report['parallel_jobs'], jobs)
        self.assertEqual(report['consumer_workers'], jobs)
        self.assertEqual(len(report['consumers']), 3)
        self.assertTrue(all(row['status'] == 'passed'
                            for row in report['consumers']))
        self.assertEqual([row['name'] for row in report['selected_images']],
                         ['f407 frames'])
        keys = [(row['consumer_index'], row['phase_index'])
                for row in report['commands']]
        self.assertEqual((keys[0][0], keys[-1][0]), (0, 0))
        self.assertEqual(keys[1:-1], sorted(keys[1:-1]))
        self.assertEqual(len(keys), len(set(keys)))
        logs = [row['log'] for row in report['commands']]
        self.assertEqual(len(logs), len(set(logs)))
        for row in report['commands']:
            self.assertEqual(row['allocated_jobs'], 1)
            self.assertEqual(row['log'], 'command-{:02d}-{:02d}.log'.format(
                row['consumer_index'], row['phase_index']))
            receipt = json.loads((self.output / row['receipt']).read_text())
            self.assertEqual(receipt['exit_code'], row['exit_code'])
            self.assertEqual(receipt['outcome'], 'completed')
            self.assertTrue(receipt['withdrawal_complete'])
            for stream in ('stdout', 'stderr'):
                identity = receipt[stream]
                path = Path(identity['path'])
                self.assertEqual(path.stat().st_size, identity['bytes'])
                self.assertEqual(hashlib.sha256(path.read_bytes()).hexdigest(),
                                 identity['sha256'])

    def test_two_independent_chains_overlap_with_one_global_job_budget(self):
        self.assert_complete_execution(2)

    def test_three_independent_chains_overlap_without_nested_job_expansion(self):
        self.assert_complete_execution(3)

    def assert_withdrawn(self, pid):
        path = Path('/proc') / str(pid) / 'stat'
        if path.exists():
            state = path.read_text().rsplit(')', 1)[1].split()[0]
            self.assertIn(state, ('Z', 'X'), 'owned process remains executable')

    def test_first_failure_cancels_and_joins_peer_parent_and_grandchild(self):
        started = time.monotonic()
        status, report = self.real_execute(mode='fail-peer')
        self.assertEqual(status, 1)
        self.assertEqual(report['status'], 'failed')
        self.assertLess(time.monotonic() - started, 6)
        self.assertEqual(report['first_failure']['exit_code'], 42)
        self.assertEqual({row['exit_code'] for row in report['commands']
                          if row['exit_code']}, {42, 130})
        self.assertFalse(any('selected f407 frames source' in ' '.join(event['argv'])
                             for event in self.events()))
        self.assertEqual(sum(row['status'] != 'not_started'
                             for row in report['consumers']), 2)
        for name in ('blocked.pid', 'grandchild.pid'):
            self.assert_withdrawn(int((self.directory / name).read_text()))
        peer = next(row for row in report['commands'] if row['exit_code'] == 130)
        receipt = json.loads((self.output / peer['receipt']).read_text())
        self.assertEqual(receipt['outcome'], 'cancelled')
        self.assertTrue(receipt['withdrawal_complete'])
        self.assertGreaterEqual(len(receipt['withdrawn_processes']), 2)
        self.assertIn('blocked consumer parent and grandchild',
                      (self.output / peer['log']).read_text())

    def test_actual_timeout_and_launch_failure_retain_truthful_results(self):
        for mode, code, outcome in (('timeout', 124, 'timed_out'),
                                     ('launch', 127, 'launch_failed')):
            with self.subTest(mode=mode):
                status, report = self.real_execute(mode=mode, jobs=1)
                self.assertEqual(status, 1)
                self.assertEqual(report['status'], 'failed')
                row = report['commands'][-1]
                self.assertEqual(row['exit_code'], code)
                self.assertEqual(report['first_failure']['exit_code'], code)
                receipt = json.loads((self.output / row['receipt']).read_text())
                self.assertEqual(receipt['outcome'], outcome)
                self.assertTrue(receipt['withdrawal_complete'])
                if mode == 'timeout':
                    self.assert_withdrawn(int(
                        (self.directory / 'blocked.pid').read_text()))

    def test_two_completed_failures_are_both_retained_before_cancellation(self):
        status, report = self.real_execute(mode='two-failures')
        self.assertEqual(status, 1)
        self.assertEqual(report['status'], 'failed')
        self.assertEqual({row['exit_code'] for row in report['failures']},
                         {42, 43})
        self.assertIn(report['first_failure']['exit_code'], (42, 43))
        self.assertFalse(any('selected f407 frames source' in ' '.join(event['argv'])
                             for event in self.events()))
        failed = [row for row in report['commands'] if row['exit_code']]
        self.assertEqual({row['exit_code'] for row in failed}, {42, 43})
        for row in failed:
            receipt = json.loads((self.output / row['receipt']).read_text())
            self.assertEqual(receipt['child_returncode'], row['exit_code'])
            self.assertEqual(receipt['outcome'], 'completed')
            self.assertTrue(receipt['withdrawal_complete'])

    def test_sigint_cancels_real_workers_before_final_failed_report(self):
        delivered = threading.Event()
        def interrupt():
            deadline = time.monotonic() + 5
            while not (self.directory / 'blocked.pid').exists():
                if time.monotonic() >= deadline:
                    return
                time.sleep(0.01)
            delivered.set()
            os.kill(os.getpid(), signal.SIGINT)
        notifier = threading.Thread(target=interrupt)
        notifier.start()
        try:
            status, report = self.real_execute(mode='interrupt')
        finally:
            notifier.join(timeout=6)
        self.assertTrue(delivered.is_set())
        self.assertFalse(notifier.is_alive())
        self.assertEqual(status, 1)
        self.assertEqual(report['status'], 'failed')
        self.assertEqual(report['first_failure']['exit_code'], 130)
        self.assertTrue(all(row['withdrawal_complete']
                            for row in report['commands']))
        self.assert_withdrawn(int((self.directory / 'blocked.pid').read_text()))

    def test_pass_is_withheld_until_blocked_validation_rejects_and_joins(self):
        result = []
        errors = []
        def execute():
            try:
                result.append(self.real_execute(mode='validation'))
            except BaseException as error:
                errors.append(error)
        worker = threading.Thread(target=execute)
        worker.start()
        try:
            # Earlier consumers run real subprocesses before this retention
            # stage. Its launch latency is not the publication contract.
            deadline = time.monotonic() + 30
            while not (self.directory / 'validation-ready').exists():
                if not worker.is_alive() or time.monotonic() >= deadline:
                    self.fail(f'retention validation did not reach its barrier: {errors!r}')
                time.sleep(0.01)
            self.assertTrue(worker.is_alive())
            self.assertFalse((self.output / 'verification.json').exists())
        finally:
            (self.directory / 'validation-release').write_text('release')
            # Join the owned executor before TemporaryDirectory cleanup. Every
            # child has the explicit eight-second process bound above; this
            # join also includes peer cancellation and report publication.
            worker.join()
        self.assertFalse(worker.is_alive())
        self.assertEqual(errors, [])
        status, report = result[0]
        self.assertEqual(status, 1)
        self.assertEqual(report['status'], 'failed')
        failed = [row for row in report['consumers'] if row['status'] == 'failed']
        self.assertTrue(any(row['name'] == 'selected f407 frames' for row in failed))


if __name__ == "__main__":
    unittest.main()
