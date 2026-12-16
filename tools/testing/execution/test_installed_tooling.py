"""Build a wheel offline, then run only its installed entry point externally."""
from contextlib import contextmanager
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
import venv
import zipfile


ROOT = Path(__file__).resolve().parents[3]


@contextmanager
def replaced(file, data):
    original = file.read_bytes()
    try:
        file.write_bytes(data)
        yield
    finally:
        file.write_bytes(original)


def run(arguments, cwd, *, status=0):
    env = os.environ.copy()
    for name in ("PYTHONPATH", "PYTHONHOME", "VIRTUAL_ENV"):
        env.pop(name, None)
    env.update(PIP_NO_INDEX="1", PIP_DISABLE_PIP_VERSION_CHECK="1",
               PYTHONNOUSERSITE="1", PYTHONDONTWRITEBYTECODE="1")
    result = subprocess.run(arguments, cwd=cwd, env=env, text=True,
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if result.returncode != status:
        raise AssertionError((arguments, result.returncode, result.stdout, result.stderr))
    return result


def wheel(directory):
    """Build from a disposable source subset, without CI or a Git checkout."""
    with tempfile.TemporaryDirectory(dir=directory) as name:
        source = Path(name)
        for pattern in ("pyproject.toml", "LICENSE", "tools/__init__.py",
                        "tools/configure/*.schema.json", "dependencies/platform-compatibility.json",
                        "tools/configure/**/*.py", "tools/nexus_tooling/**/*.py",
                        "tools/evidence/*.py", "tools/maintenance/*.py",
                        "tools/dev/*.py", "tools/measurement/*.py", "scripts/validation/junit.py",
                        "cmake/package/package_source_sdk.py"):
            for item in ROOT.glob(pattern):
                relative = item.relative_to(ROOT)
                if "tests" not in relative.parts:
                    (source / relative.parent).mkdir(exist_ok=True, parents=True)
                    shutil.copyfile(item, source / relative)
        run([sys.executable, "-I", "-B", "-m", "pip", "wheel", "--no-index", "--no-deps",
             "--no-build-isolation", "--no-cache-dir", "-w", directory, source], directory)
    artifact, = directory.glob("*.whl")
    return artifact


class InstalledToolingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temporary = tempfile.TemporaryDirectory(prefix="nx installed ")
        cls.addClassCleanup(temporary.cleanup)
        cls.directory = Path(temporary.name)
        cls.empty = cls.directory / "empty"
        cls.empty.mkdir()
        cls.wheel = wheel(cls.directory)
        environment = cls.directory / "environment"
        venv.EnvBuilder(with_pip=False).create(environment)
        binary = environment / ("Scripts" if os.name == "nt" else "bin")
        python = binary / ("python.exe" if os.name == "nt" else "python")
        cls.nx = binary / ("nx.exe" if os.name == "nt" else "nx")
        run([sys.executable, "-I", "-B", "-m", "pip", "--python", python, "install",
             "--no-index", "--no-deps", "--no-cache-dir", cls.wheel], cls.empty)
        probe = """
import importlib.util
assert all(importlib.util.find_spec(n) is None for n in ('tools', 'scripts'))
"""
        run([python, "-c", probe], cls.empty)
        original = cls.directory / "export"
        run([sys.executable, "-I", "-B", ROOT / "cmake/package/package_source_sdk.py",
             "--source", ROOT, "--output", original, "--development-fixture"], cls.empty)
        prefix = original.rename(cls.directory / "relocated SDK")
        cls.sdk = prefix / "share/nexus/src"
        cls.manifest = cls.sdk / ".nexus-source-sdk.json"
        cls.identity = json.loads(cls.manifest.read_bytes())
        cls.options = ["--sdk-prefix", prefix, "--expected-revision", cls.identity["source_revision"]]
        cls.fixture = [*cls.options, "--allow-development-fixture"]
        cls.assembly = cls.directory / "qiming.toml"
        shutil.copyfile(cls.sdk / "tools/configure/assemblies/qiming-baremetal-gpio.toml", cls.assembly)

    def invoke(self, *args, status=0):
        result = run([self.nx, *args], self.empty, status=status)
        self.assertEqual(list(self.empty.iterdir()), [])
        return result

    def test_wheel_alone_serves_the_editor_schemas(self):
        with zipfile.ZipFile(self.wheel) as package:
            for name in package.namelist():
                self.assertTrue(name.startswith("nexus_tooling/") or ".dist-info/" in name, name)
        policy = json.loads((ROOT / "dependencies/platform-compatibility.json").read_bytes())
        self.assertIn(policy["semantic_version"], self.invoke("--version").stdout)
        for kind in ("assembly", "soc-package"):
            expected = (ROOT / "tools/configure" / (kind + ".schema.json")).read_text()
            self.assertEqual(json.loads(self.invoke("schema", kind).stdout), json.loads(expected))

    def test_checkout_invocations_share_the_development_driver_and_preserve_failures(self):
        self.assertIn("Python:", self.invoke("doctor", "--checkout", ROOT).stdout)
        checkout = self.directory / "trusted checkout"
        (checkout / ".git").mkdir(parents=True)
        driver = checkout / "tools/dev/dev.py"
        driver.parent.mkdir(parents=True)
        driver.write_text("import json, sys\nprint(json.dumps(sys.argv[1:]))\nsys.exit(19)\n")
        for action in ("configure", "build", "test", "check", "verify"):
            with self.subTest(action=action):
                options = (["--jobs", "2", "--parallel-modes", "1", "--presets", "native-debug"]
                           if action == "verify" else ["--preset", "native-debug"])
                if action == "build":
                    options += ["--target", "consumer"]
                result = self.invoke(action, "--checkout", checkout, *options, status=19)
                wanted = "matrix" if action == "verify" else action
                self.assertEqual(json.loads(result.stdout), [wanted, *options])
        self.invoke("test", "--checkout", self.sdk, "--preset", "native-debug", status=1)
        self.invoke("verify", "--checkout", checkout, *self.fixture, status=2)
        self.invoke("build", "--checkout", checkout, "--build-dir", self.empty, status=2)
        self.invoke("check", "--checkout", checkout, "--assembly", self.assembly, status=2)
        self.invoke("configure", "--checkout", checkout, "--preset", "native-debug",
                    "--expected-revision", "f" * 40, status=2)
        self.invoke("build", *self.fixture, "--preset", "native-debug", status=2)
        self.invoke("prepare", "--checkout", checkout, "--preset", "native-debug",
                    "--assembly", self.assembly, status=2)
        self.invoke("sdk", "verify", *self.fixture, status=2)

    @unittest.skipUnless(os.name == "posix", "POSIX process replacement")
    def test_terminating_only_nx_drains_cmake_before_releasing_the_lock(self):
        from tools.dev.build_lock import build_lock

        checkout = self.directory / "cancel checkout"
        (checkout / ".git").mkdir(parents=True)
        for name in ("tools/dev", "tools/evidence"):
            shutil.copytree(ROOT / name, checkout / name)
        build = checkout / "build/probe"
        (checkout / "CMakePresets.json").write_text(json.dumps({
            "version": 6, "configurePresets": [
                {"name": "probe", "generator": "Ninja", "binaryDir": str(build)}]}))
        (checkout / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\nproject(probe NONE)\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/ready" "started")\n'
            'execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 4)\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/done" "completed")\n')
        with subprocess.Popen([self.nx, "configure", "--checkout", checkout,
                               "--preset", "probe"], cwd=self.empty) as child:
            deadline = time.monotonic() + 15
            while not (build / "ready").exists() and child.poll() is None:
                if time.monotonic() >= deadline:
                    self.fail("CMake did not start")
                time.sleep(0.01)
            child.terminate()
            self.assertEqual(child.wait(timeout=12), 130)
        with build_lock(build):
            self.assertFalse((build / "done").exists())
            receipt = checkout / "build/quality/developer-command.command.json"
            self.assertTrue(json.loads(receipt.read_bytes())["withdrawal_complete"])

    def test_relocated_verified_sdk_checks_and_generates_a_real_bundle(self):
        self.assertFalse((self.sdk / "scripts/ci").exists())
        summary = json.loads(self.invoke("verify", *self.fixture).stdout)
        self.assertFalse(summary["publishable"])
        self.assertEqual(summary["snapshot_sha256"], self.identity["snapshot_sha256"])
        args = [*self.fixture, "--assembly", self.assembly]
        checked = self.invoke("check", *args)
        self.assertIn("STM32F407ZGT6", checked.stdout)
        output = self.directory / "generated"
        self.invoke("configure", *args, "--output", output)
        resolved = json.loads((output / "resolved.json").read_bytes())
        self.assertEqual(resolved["part"], "STM32F407ZGT6")
        self.assertIn(resolved["configuration_sha256"], checked.stdout)
        self.assertFalse(any(self.sdk.rglob("*.pyc")))
        self.assertEqual(json.loads(self.invoke("verify", *self.fixture).stdout), summary)

    def test_prepare_and_export_select_an_explicit_checkout_only(self):
        report = self.directory / "prepare.json"
        # Hook snapshots and development checkouts can have pending edits.
        # Preparation requires committed gitlinks even in offline mode.
        dirty = run(["git", "status", "--porcelain", "--ignore-submodules=all",
                     "--untracked-files=all"], ROOT).stdout
        prepared = self.invoke("prepare", "--checkout", ROOT, "--assembly", self.assembly,
                               "--report", report, status=1 if dirty else 0)
        if dirty:
            self.assertIn("uncommitted", prepared.stderr)
            self.assertFalse(report.exists())
        else:
            selected = json.loads(report.read_bytes())
            self.assertEqual(selected["scope"], "assembly")
            self.assertEqual(selected["family"], "stm32f4")
            self.assertFalse(selected["network_authorized"])
        export = self.directory / "selected SDK"
        result = self.invoke("package", "--checkout", ROOT, "--output", export,
                             "--development-fixture")
        self.assertFalse(json.loads(result.stdout)["publishable"])
        self.invoke("verify", "--sdk-prefix", export, "--allow-development-fixture")
        self.invoke("prepare", "--checkout", ROOT, "--preset", "stm32-qiming-baremetal",
                    status=1 if dirty else 0)
        self.invoke("prepare", "--checkout", self.sdk, "--assembly", self.assembly, status=1)
        self.invoke("prepare", "--checkout", ROOT, "--assembly", self.assembly,
                    "--allow-net", status=2)

    def test_external_elf_build_inspection_and_ctest_use_the_selected_sdk(self):
        self.assertIn("Verified source SDK", self.invoke("doctor", *self.fixture).stdout)
        project = self.directory / "consumer"
        project.mkdir()
        assembly = project / "app.toml"
        shutil.copyfile(self.assembly, assembly)
        (project / "main.c").write_text("int main(void) { return 0; }\n")
        (project / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.31)\n'
            'project(external LANGUAGES C ASM)\n'
            'find_package(Nexus CONFIG REQUIRED)\n'
            'nexus_add_platform(ASSEMBLY app.toml)\n'
            'nexus_add_firmware(image SOURCES main.c)\n'
            'get_target_property(bundle Nexus::Platform NEXUS_CONFIG_DIR)\n'
            'file(WRITE "${CMAKE_BINARY_DIR}/config.txt" "${bundle}")\n'
            'enable_testing()\n'
            'add_test(NAME measure COMMAND "${Python3_EXECUTABLE}" -I -B\n'
            '    "${Nexus_SOURCE_DIR}/tools/measurement/resources.py"\n'
            '    --require-cpu --elf "$<TARGET_FILE:image>"\n'
            '    --resolved "${bundle}/resolved.json" --budget "${bundle}/resource-budget.json"\n'
            '    --report "${CMAKE_BINARY_DIR}/ctest-budget.json")\n')
        build = self.directory / "external build"
        run(["cmake", "-G", "Ninja", "-S", project, "-B", build,
             f"-DCMAKE_PREFIX_PATH={self.sdk.parents[2]}",
             "-DNEXUS_ALLOW_SOURCE_SDK_FIXTURE=ON",
             f"-DCMAKE_TOOLCHAIN_FILE={self.sdk}/cmake/toolchains/arm-gcc.cmake"], self.empty)
        args = [*self.fixture, "--build-dir", build]
        self.invoke("build", *args, "--target", "image")
        bundle = Path((build / "config.txt").read_text())
        manifest = build / "bin/image.manifest.json"
        inspect_manifest = ["inspect", "artifact", *self.fixture, "--manifest", manifest]
        self.assertEqual(json.loads(self.invoke(*inspect_manifest).stdout),
                         json.loads(manifest.read_bytes()))
        self.invoke(*inspect_manifest, "--elf", build / "bin/image.elf", status=2)
        binary = build / "bin/image.bin"
        with replaced(binary, b"stale"):
            self.invoke(*inspect_manifest, status=1)
            self.invoke("build", *args, "--target", "image", status=2)
        self.invoke("build", *args, "--target", "image")
        report = build / "observed.json"
        inspect = ["inspect", "artifact", *self.fixture, "--elf", build / "bin/image.elf",
                   "--resolved", bundle / "resolved.json",
                   "--budget", bundle / "resource-budget.json", "--report", report]
        self.invoke(*inspect)
        measured = json.loads(report.read_bytes())
        self.assertEqual(measured["status"], "passed")
        self.assertEqual(measured["physical_status"], "not_executed")
        self.invoke("test", *args)
        self.assertEqual(json.loads((build / "ctest-budget.json").read_bytes()), measured)
        receipt = json.loads((build / "ctest-results.execution.json").read_bytes())
        self.assertEqual(receipt["execution"]["passed"], 1)
        self.assertFalse(receipt["qualification"])
        self.assertFalse((self.sdk / "build").exists())
        with self.subTest(rejection="wrong SDK for resource remeasurement"):
            other = self.directory / "second SDK"
            shutil.copytree(self.sdk.parents[2], other)
            cross = [other if arg == self.sdk.parents[2] else arg for arg in inspect]
            self.invoke(*cross, status=1)
            self.assertEqual(json.loads(report.read_bytes())["status"], "failed")
        with self.subTest(rejection="consumer cache redirected to an identical SDK"):
            cache = build / "CMakeCache.txt"
            metadata = cache.stat()
            old = os.fsencode((self.sdk.parents[2] / "lib/cmake/Nexus").as_posix())
            new = os.fsencode((other / "lib/cmake/Nexus").as_posix())
            self.assertIn(old, cache.read_bytes())
            redirected = [other if arg == self.sdk.parents[2] else arg for arg in args]
            with replaced(cache, cache.read_bytes().replace(old, new)):
                os.utime(cache, ns=(metadata.st_atime_ns, metadata.st_mtime_ns))
                for action in ("build", "test"):
                    with self.subTest(action=action):
                        self.invoke(action, *redirected, status=2)
            os.utime(cache, ns=(metadata.st_atime_ns, metadata.st_mtime_ns))
        with self.subTest(rejection="omitted registered image"):
            registry = build / "CMakeFiles/nexus-images.txt"
            with replaced(registry, (str(build / "bin" / "sibling") + "\n").encode()):
                self.invoke("build", *args, "--target", "image", status=2)
            original = registry.read_bytes()
            try:
                registry.unlink()
                with replaced(binary, b"stale"):
                    self.invoke("build", *args, "--target", "image", status=2)
            finally:
                registry.write_bytes(original)
        with replaced(build / "bin/image.elf", b"not an ELF"):
            self.invoke(*inspect, status=1)
            self.assertEqual(json.loads(report.read_bytes())["status"], "failed")
            self.invoke("test", *args, status=8)
        cache = build / "CMakeCache.txt"
        with replaced(cache, cache.read_bytes().replace(b"Nexus_DIR:", b"Other_DIR:")):
            self.invoke("build", *args, status=2)
        board = self.sdk / "boards/stm32f407_qiming_v31/board.json"
        with replaced(board, board.read_bytes() + b"\n"):
            for command in ("build", "test"):
                self.invoke(command, *args, status=1)

    def test_explain_uses_the_same_relocated_assembly_and_dependency_graph(self):
        args = [*self.fixture, "--assembly", self.assembly]
        config = json.loads(self.invoke("explain", "config", *args, "--json").stdout)
        deps = json.loads(self.invoke("explain", "dependencies", *args, "--json").stdout)
        for key in ("board", "part", "backend", "configuration_sha256",
                    "source_dependencies", "components", "claims", "inputs"):
            self.assertEqual(deps[key], config[key], key)
        self.assertEqual(deps["required_io_domains"], ["gpio"])
        self.assertTrue(deps["source_dependencies"])
        self.assertIn(deps["source_dependencies"][0]["path"],
                      self.invoke("explain", "dependencies", *args).stdout)
        self.assertIn("led0", self.invoke("explain", "config", *args).stdout)
        other = self.directory / "tighter.toml"
        other.write_text(self.assembly.read_text().replace("65536", "61440"))
        delta = json.loads(self.invoke("explain", "impact", *args, "--against",
                                        other, "--json").stdout)
        self.assertEqual(delta["before_configuration"], config["configuration_sha256"])
        self.assertNotEqual(delta["after_configuration"], delta["before_configuration"])
        self.assertIn("memory_budgets.flash_load_bytes", [c["path"] for c in delta["changes"]])
        self.invoke("explain", "impact", *args, status=2)
        self.invoke("explain", "config", *args, "--against", other, status=2)
        with replaced(other, b"schema = 0\n"):
            result = self.invoke("explain", "impact", *args, "--against", other,
                                 "--diagnostics-json", status=1)
            self.assertIn("code", json.loads(result.stderr))
        board = self.sdk / "boards/stm32f407_qiming_v31/board.json"
        with replaced(board, board.read_bytes() + b"\n"):
            for view in ("dependencies", "config"):
                result = self.invoke("explain", view, *args, status=1)
                self.assertIn("identity changed", result.stderr)

    def test_only_the_full_development_flag_admits_a_fixture(self):
        output = self.directory / "abbreviated"
        for command in (("verify",), ("check", "--assembly", self.assembly),
                        ("explain", "config", "--assembly", self.assembly),
                        ("configure", "--assembly", self.assembly, "--output", output)):
            for option in ("--a", "--allow", "--allow-development"):
                with self.subTest(command=command[0], option=option):
                    result = self.invoke(*command, *self.options, option, status=2)
                    self.assertIn(option, result.stderr)
                    self.assertFalse(output.exists())

    def test_admission_requires_an_explicit_matching_sdk(self):
        self.invoke("check", "--assembly", self.assembly, status=2)
        result = self.invoke("verify", *self.options, status=1)
        self.assertIn("not publishable", result.stderr)
        mismatch = [*self.options[:3], "0" * 40, "--allow-development-fixture"]
        result = self.invoke("check", *mismatch, "--assembly", self.assembly, status=1)
        self.assertIn("revision", result.stderr)
        invalid = {**self.identity, "schema": self.identity["schema"] + 1}
        with replaced(self.manifest, json.dumps(invalid).encode()):
            result = self.invoke("verify", *self.fixture, status=1)
            self.assertIn("schema", result.stderr)

    def test_a_rehashed_foreign_verifier_is_not_the_installed_tool(self):
        name = "cmake/package/package_source_sdk.py"
        foreign = (self.sdk / name).read_bytes() + b"\n"
        files = {**self.identity["files_sha256"], name: hashlib.sha256(foreign).hexdigest()}
        snapshot = json.dumps(files, sort_keys=True, separators=(",", ":")).encode()
        invalid = {**self.identity, "files_sha256": files,
                   "snapshot_sha256": hashlib.sha256(snapshot).hexdigest()}
        with replaced(self.sdk / name, foreign), replaced(self.manifest, json.dumps(invalid).encode()):
            result = self.invoke("check", *self.fixture, "--assembly", self.assembly, status=1)
            self.assertIn(name, result.stderr)

    def test_linked_entry_cannot_switch_the_selected_engine(self):
        name = "tools/configure/configure.py"
        script = self.sdk / name
        with tempfile.TemporaryDirectory(dir=self.directory) as other:
            prefix = shutil.copytree(self.sdk.parents[2], Path(other) / "other SDK")
            original = script.rename(Path(other) / "original.py")
            try:
                script.symlink_to(prefix / "share/nexus/src" / name)
                result = self.invoke("check", *self.fixture, "--assembly", self.assembly, status=1)
                self.assertIn(name, result.stderr)
            finally:
                script.unlink(missing_ok=True)
                original.rename(script)

    def test_existing_rejections_do_not_publish_output(self):
        output = self.directory / "invalid"
        args = ["configure", *self.fixture, "--assembly", self.assembly, "--output", output]
        with replaced(self.assembly, b"schema = 0\n"):
            result = self.invoke(*args, "--diagnostics-json", status=1)
            self.assertIn("code", json.loads(result.stderr))
        self.assertFalse(output.exists())
        board = self.sdk / "boards/stm32f407_qiming_v31/board.json"
        with replaced(board, board.read_bytes() + b"\n"):
            result = self.invoke(*args, status=1)
            self.assertIn("identity changed", result.stderr)
        self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
