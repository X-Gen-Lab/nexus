"""Rebuild actual F407 artifacts and resource checks through production CMake."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]


class ArtifactBuildTests(unittest.TestCase):
    def test_direct_target_recovers_artifacts_and_rechecks_all_checker_inputs(self):
        cmake = shutil.which("cmake")
        self.assertIsNotNone(cmake, "CMake is required for ARM build contracts")
        self.assertIsNotNone(shutil.which("arm-none-eabi-gcc"),
                             "ARM GCC is required for ARM build contracts")
        with tempfile.TemporaryDirectory(prefix="Nexus ARM artifact contract ") as value:
            root = Path(value)
            source = root / "consumer with spaces"
            source.mkdir()
            build = root / "build with spaces"
            checker = source / "checker"
            assembly = source / "assembly.toml"
            assembly.write_bytes((ROOT / "tools/configure/assemblies/"
                                  "qiming-baremetal-empty.toml").read_bytes())
            modules = ("tools/measurement/resources.py", "tools/measurement/elf.py",
                       "tools/evidence/common.py", "tools/evidence/identity.py",
                       "tools/configure/memory.py")
            for module in modules:
                destination = checker / module
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / module, destination)
            header = source / "private.h"
            header.write_text("#define EXIT_FAILED 1\n")
            (source / "main.c").write_text(
                '#include "private.h"\n'
                '#include "nexus_bindings.h"\n'
                '#include "nexus_image.h"\n'
                '_Static_assert(sizeof(NEXUS_IMAGE_SHA256) == 65, "image digest");\n'
                'int main(void) {\n'
                '    nx_platform_start_result_t result = nx_platform_start();\n'
                '    return result.primary == NX_SUCCESS ? 0 : EXIT_FAILED;\n}\n')
            (source / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.31)\n'
                'project(artifact_consumer LANGUAGES C ASM)\n'
                'set(CMAKE_EXPORT_COMPILE_COMMANDS ON)\n'
                'set(NEXUS_BUILD_TESTS OFF CACHE BOOL "")\n'
                'set(NEXUS_BUILD_WORKLOAD OFF CACHE BOOL "")\n'
                f'set(NEXUS_ASSEMBLY_FILE "{assembly.as_posix()}")\n'
                f'find_package(Nexus CONFIG REQUIRED PATHS "{ROOT.as_posix()}/cmake" NO_DEFAULT_PATH)\nnexus_add_platform(ASSEMBLY "${{NEXUS_ASSEMBLY_FILE}}")\n'
                'get_target_property(config Nexus::Platform NEXUS_CONFIG_DIR)\n'
                'file(WRITE "${CMAKE_BINARY_DIR}/config-dir.txt" "${config}")\n'
                'nexus_add_stm32f4_sleep(platform_sleep)\n'
                'nexus_add_firmware(graph_app SOURCES main.c LIBRARIES platform_sleep)\n'
                f'set_property(TARGET nexus_platform PROPERTY NEXUS_SOURCE_DIR '
                f'"{checker.as_posix()}")\n'
                'nexus_add_firmware(app SOURCES main.c LIBRARIES platform_sleep)\n'
                'file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/sleep-policy.txt" '
                'CONTENT "$<TARGET_PROPERTY:platform_sleep,'
                'INTERPROCEDURAL_OPTIMIZATION>\\n")\n')
            commands = []
            environment = dict(os.environ)
            environment.pop("PYTHONPATH", None)

            def run(*arguments, success=True):
                completed = subprocess.run(arguments, capture_output=True,
                                           text=True, timeout=180, check=False,
                                           env=environment)
                commands.append({"argv": list(arguments),
                                 "returncode": completed.returncode,
                                 "stdout": completed.stdout,
                                 "stderr": completed.stderr})
                if success:
                    self.assertEqual(completed.returncode, 0,
                                     completed.stdout + completed.stderr)
                else:
                    self.assertNotEqual(completed.returncode, 0,
                                        completed.stdout + completed.stderr)
                return completed

            run(cmake, "-S", str(source), "-B", str(build), "-G", "Ninja",
                f"-DCMAKE_TOOLCHAIN_FILE={ROOT}/cmake/toolchains/arm-gcc.cmake")
            config = Path((build / "config-dir.txt").read_text())
            self.assertTrue(config.is_relative_to(build))
            catalog = config / "configuration_code_paths.json"
            for relative, original in json.loads(catalog.read_text()).items():
                destination = checker / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(original, destination)

            def compile_application(*, success=True):
                return run(cmake, "--build", str(build), "--target", "app",
                           "--parallel", "1", success=success)

            compile_application()
            artifacts = [build / "bin" / ("app" + suffix)
                         for suffix in (".elf", ".bin", ".map", ".resources.json")]
            for artifact in artifacts:
                self.assertTrue(artifact.is_file(), artifact)
            # __FILE__ is part of loadable fault diagnostics, even without DWARF.
            image = artifacts[1].read_bytes()
            self.assertFalse(os.fsencode(ROOT) in image, "absolute Nexus prefix in flash")
            self.assertTrue(b"nexus/soc/stm32/stm32f4/system/clock.c\0" in image,
                          "clock fault must retain its source identity")
            elf_digest = hashlib.sha256(artifacts[0].read_bytes()).hexdigest()
            report = json.loads(artifacts[-1].read_text())
            self.assertEqual(report["status"], "passed")
            self.assertEqual(report["physical_status"], "not_executed")
            no_change = compile_application()
            self.assertIn("no work to do", no_change.stdout)
            for item in (source / "main.c", header):
                item.write_text(item.read_text() + "\n/* private source change */\n")
                rebuilt = compile_application()
                self.assertEqual(rebuilt.stdout.count("Building C object"), 1)
                self.assertIn("Linking C executable", rebuilt.stdout)
            linker = config / "memory.ld"
            linker.write_text(linker.read_text() + "\n/* linker change */\n")
            self.assertIn("Linking C executable", compile_application().stdout)
            for artifact in artifacts[1:]:
                artifact.unlink()
                recovered = compile_application()
                self.assertIn("ELF budget: passed", recovered.stdout)
                self.assertTrue(artifact.is_file())
                self.assertEqual(hashlib.sha256(artifacts[0].read_bytes()).hexdigest(),
                                 elf_digest)
            declared_checkers = (*modules, "tools/configure/configure.py",
                                 "tools/configure/generation/emission.py")
            query = run("ninja", "-C", str(build), "-t", "query",
                        "CMakeFiles/app.budget-inputs")
            for module in declared_checkers:
                self.assertIn(str(checker / module), query.stdout)
            # The generated graph covers every input. Exercise execution for a
            # checker and a resolver input without repeating the same recheck.
            for module in (modules[0], declared_checkers[-1]):
                with (checker / module).open("a") as file:
                    file.write("\n# Incremental contract input mutation.\n")
                checked = compile_application()
                self.assertIn("ELF budget: passed", checked.stdout)
                self.assertNotIn("Linking C executable", checked.stdout, module)
                self.assertEqual(hashlib.sha256(artifacts[0].read_bytes()).hexdigest(),
                                 elf_digest)
            budget = config / "resource-budget.json"
            original_budget = budget.read_bytes()
            changed = json.loads(original_budget)
            changed["flash_loaded_max"] = 0
            budget.write_text(json.dumps(changed))
            failed = compile_application(success=False)
            self.assertIn("ELF budget: failed", failed.stdout)
            self.assertEqual(json.loads(artifacts[-1].read_text())["status"], "failed")
            for artifact in artifacts[:-1]:
                self.assertFalse(artifact.exists(), f"Rejected image still published: {artifact}")
            budget.write_bytes(original_budget)
            self.assertIn("Linking C executable", compile_application().stdout)
            final_report = json.loads(artifacts[-1].read_text())
            self.assertEqual(final_report["status"], "passed")
            compile_commands = json.loads((build / "compile_commands.json").read_text())
            app_command = next(entry["command"] for entry in compile_commands
                               if entry["file"] == str(source / "main.c"))
            self.assertNotIn("-Werror", app_command)
            for flag in ("-mcpu=cortex-m4", "-mfloat-abi=hard", "-fshort-enums"):
                self.assertIn(flag, app_command)
            assembly.write_text(assembly.read_text().replace(
                'optimization = "Os"', 'optimization = "Os-lto"'))
            compile_application()
            self.assertEqual((build / "sleep-policy.txt").read_text().strip(), "ON")
            lto_commands = json.loads((build / "compile_commands.json").read_text())
            for entry in lto_commands:
                if entry["file"].endswith(("/main.c", "/system.c", "/sleep.c")):
                    self.assertIn("-flto", entry["command"])
            lto_report = json.loads(artifacts[-1].read_text())
            self.assertEqual(lto_report["status"], "passed")
            board = source / "board/board.json"
            board.parent.mkdir()
            board_bytes = (ROOT / "boards/stm32f407_qiming_v31/board.json").read_bytes()
            board.write_bytes(board_bytes)
            assembly.write_text(assembly.read_text().replace(
                'board = "stm32f407_qiming_v31"', 'board_package = "board"'))
            compile_application()
            inputs = config / "input_paths.json"
            self.assertIn(str(board), json.loads(inputs.read_text()).values())
            board.write_text("{invalid")
            compile_application(success=False)
            board.unlink()
            compile_application(success=False)
            board.write_bytes(board_bytes)
            compile_application()
            # An ordinary relink checks the static identity in the generated
            # command, even if a modified projection retained its Ninja mtime.
            def graph_build(success=True):
                return run(cmake, "--build", str(build), "--target", "graph_app",
                           "--parallel", "1", success=success)
            graph_build()
            generated = config / "resolved.json"
            original, times = generated.read_bytes(), generated.stat()
            generated.write_bytes(original + b"\n")
            os.utime(generated, ns=(times.st_atime_ns, times.st_mtime_ns))
            header.write_text(header.read_text() + "\n/* relink application */\n")
            graph_build(success=False)
            graph_report = build / "bin/graph_app.resources.json"
            self.assertIn("projection", json.loads(graph_report.read_bytes())["failure"])
            self.assertFalse((build / "bin/graph_app.elf").exists())
            generated.write_bytes(original)
            self.assertIn("ELF budget: passed", graph_build().stdout)
            graph_elf = build / "bin/graph_app.elf"
            graph_map = build / "bin/graph_app.map"
            graph_bin = build / "bin/graph_app.bin"
            images = (graph_elf, graph_map, graph_bin)

            with self.subTest(change="missing manifest producer"):
                temporary = root / "copy.elf"
                stamp = root / "inputs"
                receipt = root / "copy.manifest.json"
                temporary.write_bytes(graph_elf.read_bytes())
                receipt.write_text("{}")
                stamp.touch()
                os.utime(stamp, (1, 1))
                stamp_time = stamp.stat().st_mtime_ns
                for script in ("RecheckFirmware", "FinalizeFirmware"):
                    with self.subTest(script=script):
                        (root / "copy.map.pending").write_bytes(graph_map.read_bytes())
                        result = run(cmake, f"-Dimage={temporary}", f"-Dstamp={stamp}",
                                     f"-Dmanifest={receipt}", f"-Dmap={root}/copy.map",
                                     f"-Dreport={root}/copy.resources.json",
                                     f"-Dbinary={root}/copy.bin",
                                     f"-Dobjcopy={shutil.which('arm-none-eabi-objcopy')}",
                                     f"-Dcommand={cmake};-E;true", "-P",
                                     str(ROOT / f"cmake/platform/{script}.cmake"),
                                     success=script == "RecheckFirmware")
                        if script == "RecheckFirmware":
                            self.assertFalse(receipt.exists())
                            self.assertGreater(stamp.stat().st_mtime_ns, stamp_time)
                        else:
                            self.assertIn("manifest", result.stderr)
                            self.assertFalse(temporary.exists())

            def digest(path):
                return hashlib.sha256(path.read_bytes()).hexdigest()

            def checked():
                data = json.loads(graph_report.read_bytes())
                self.assertEqual(data["status"], "passed")
                self.assertEqual(data["resolved"]["sha256"], digest(generated))
                self.assertEqual(data["elf"]["sha256"], digest(graph_elf))
                self.assertEqual(data["budget"]["sha256"], digest(budget))
                self.assertIn(digest(assembly), [item["file"]["sha256"]
                              for item in data["configuration_inputs"]])
                return json.loads(generated.read_bytes())

            trials = {}
            manifest = graph_elf.with_suffix(".manifest.json")

            def observe(change, command):
                audit = json.loads(graph_report.read_bytes())
                resolved = json.loads(generated.read_bytes())
                output = command.stdout
                # Read the bytes in the consumer build, independently of the
                # link receipt. Keep the command index for failure diagnosis.
                trial = trials[change] = {
                    "command_index": len(commands) - 1,
                    "returncode": command.returncode,
                    "compiles": len(re.findall(
                        r"^\[\d+/\d+\] Building (?:C|ASM) object ",
                        output, re.MULTILINE)),
                    "links": output.count("Linking C executable"),
                    "checks": output.count("ELF budget: "),
                    "status": audit["status"], "violations": audit["violations"],
                    "budget": json.loads(budget.read_bytes()),
                    "metrics": audit["metrics"],
                    "configuration_sha256": resolved["configuration_sha256"],
                    "image_sha256": resolved["image_sha256"],
                    "assembly": digest(assembly),
                    "bundle": {p.name: digest(p) for p in config.iterdir()},
                    "objects": {p.relative_to(build).as_posix(): digest(p)
                                for p in object_files},
                    "elf": digest(graph_elf) if graph_elf.exists() else None,
                    "manifest": digest(manifest) if manifest.exists() else None,
                }
                self.assertEqual(trial["status"],
                                 "failed" if command.returncode else "passed")
                return trial

            author = assembly.read_text()
            before = checked()
            object_files = [Path(row["object"]["path"]) for row in
                            json.loads(manifest.read_bytes())["graph"]["compilations"]]
            unchanged = observe("unchanged", graph_build())
            self.assertEqual((unchanged["compiles"], unchanged["links"],
                              unchanged["checks"]), (0, 0, 0))
            main = source / "main.c"
            main.write_text(main.read_text().replace(
                "int main(void) {", "int main(void) {\n    static volatile int active;"
                "\n    active = 1;\n    (void)active;"))
            edited = observe("source", graph_build())
            self.assertEqual((edited["compiles"], edited["links"]), (1, 1))
            self.assertNotEqual(edited["objects"], unchanged["objects"])
            self.assertNotEqual(edited["elf"], unchanged["elf"])
            self.assertEqual(edited["bundle"], unchanged["bundle"])
            checked()
            initial = [(digest(path), path.stat().st_mtime_ns) for path in images]

            def recheck_without_rebuild(before, change):
                command = graph_build()
                log = command.stdout
                trial = observe(change, command)
                self.assertEqual(trial["objects"], edited["objects"])
                for name, sha in edited["bundle"].items():
                    if name.endswith((".c", ".h", ".ld")):
                        self.assertEqual(trial["bundle"][name], sha, name)
                self.assertIn("ELF budget: passed", log)
                self.assertNotIn("Building C object", log)
                self.assertNotIn("Linking C executable", log)
                after = checked()
                self.assertNotEqual(before["configuration_sha256"],
                                    after["configuration_sha256"])
                self.assertEqual(before["image_sha256"], after["image_sha256"])
                self.assertEqual([(digest(path), path.stat().st_mtime_ns)
                                  for path in images], initial)
                self.assertIn("no work to do", graph_build().stdout)
                return after

            with self.subTest(change="unselected board binding"):
                facts = json.loads(board_bytes)
                led = next(row for row in facts["bindings"] if row["id"] == "led0")
                led["initial"] = 0
                board.write_text(json.dumps(facts))
                before = recheck_without_rebuild(before, "unselected")
            for flash, ram in ((61440, 32768), (61440, 28672)):
                with self.subTest(flash=flash, ram=ram):
                    assembly.write_text(author.replace("65536", str(flash)).replace(
                        "32768", str(ram)))
                    label = "ram_limit" if ram == 28672 else "flash_limit"
                    before = recheck_without_rebuild(before, label)
                    limits = trials[label]["budget"]
                    self.assertEqual(limits["flash_loaded_max"], flash)
                    self.assertIn(ram, limits["ram_reserved_max"].values())
            with self.subTest(change="layout"):
                threshold = assembly.read_text()
                assembly.write_text(threshold.replace("2048", "3072"))
                command = graph_build()
                layout = observe("layout", command)
                self.assertIn("ELF does not bind this resolved configuration",
                              command.stdout)
                self.assertEqual(layout["links"], 1)
                self.assertNotEqual(layout["bundle"]["memory.ld"],
                                    edited["bundle"]["memory.ld"])
                self.assertNotEqual(layout["elf"], edited["elf"])
                changed_layout = checked()
                self.assertNotEqual(before["image_sha256"], changed_layout["image_sha256"])
            with self.subTest(change="overrun"):
                assembly.write_text(assembly.read_text().replace("61440", "64"))
                rejected = graph_build(success=False)
                self.assertIn("ELF budget: failed", rejected.stdout)
                overrun = observe("overrun", rejected)
                self.assertEqual((overrun["compiles"], overrun["links"],
                                  overrun["checks"]), (0, 0, 1))
                self.assertTrue(json.loads(graph_report.read_bytes())["violations"])
                self.assertFalse(any(path.exists() for path in images))
            assembly.write_text(author)
            graph_build()
            checked()
            with self.subTest(change="invalid assembly"):
                link = build / "CMakeFiles/graph_app.nexus-link.json"
                link.touch()
                assembly.write_text(author + "bad_budget_field = 2\n")
                rejected = graph_build(success=False)
                self.assertIn("Configuration rejected", rejected.stdout + rejected.stderr)
                self.assertFalse(link.exists())
                self.assertFalse(any(path.exists() for path in (*images, graph_report)))
            assembly.write_text(author)
            graph_build()
            checked()
            with self.subTest(change="link error"):
                working = main.read_bytes()
                main.write_text("extern int missing(void);\n"
                                "int main(void) { return missing(); }\n")
                rejected = graph_build(success=False)
                main.write_bytes(working)
                self.assertIn("missing", rejected.stdout + rejected.stderr)
                self.assertFalse(any(path.exists() for path in (*images, graph_report)))
            graph_build()
            checked()
            compile_application()
            destination = os.environ.get("NEXUS_BUILD_CONTRACT_EVIDENCE_DIR")
            if destination:
                output = Path(destination)
                output.mkdir(parents=True, exist_ok=True)
                result = {"schema_version": 1, "kind": "build_artifacts_contract",
                          "physical_status": "not_executed", "commands": commands,
                          "incremental": trials,
                          "declared_translation_units": len(json.loads(
                              (build / "compile_commands.json").read_text())),
                          "first_build_compiled_translation_units": len(re.findall(
                              r"^\[\d+/\d+\] Building (?:C|ASM) object ",
                              commands[1]["stdout"], re.MULTILINE)),
                          "non_lto_resource_report": final_report,
                          "final_resource_report": lto_report,
                          "artifacts": [{"name": artifact.name,
                                         "bytes": artifact.stat().st_size,
                                         "sha256": hashlib.sha256(
                                             artifact.read_bytes()).hexdigest()}
                                        for artifact in artifacts]}
                (output / "arm-artifacts-contract.json").write_text(
                    json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    unittest.main()
