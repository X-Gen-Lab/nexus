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
        run([python, "-c", "import importlib.util as u; "
             "assert all(u.find_spec(n) is None for n in ('tools', 'scripts'))"], cls.empty)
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

    def test_relocated_verified_sdk_checks_and_generates_a_real_bundle(self):
        self.assertFalse((self.sdk / "scripts/ci").exists())
        summary = json.loads(self.invoke("sdk", "verify", *self.fixture).stdout)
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
        self.assertEqual(json.loads(self.invoke("sdk", "verify", *self.fixture).stdout), summary)

    def test_only_the_full_development_flag_admits_a_fixture(self):
        output = self.directory / "abbreviated"
        for command in (("sdk", "verify"), ("check", "--assembly", self.assembly),
                        ("configure", "--assembly", self.assembly, "--output", output)):
            for option in ("--a", "--allow", "--allow-development"):
                with self.subTest(command=command[0], option=option):
                    result = self.invoke(*command, *self.options, option, status=2)
                    self.assertIn(option, result.stderr)
                    self.assertFalse(output.exists())

    def test_admission_requires_an_explicit_matching_sdk(self):
        self.invoke("check", "--assembly", self.assembly, status=2)
        result = self.invoke("sdk", "verify", *self.options, status=1)
        self.assertIn("not publishable", result.stderr)
        mismatch = [*self.options[:3], "0" * 40, "--allow-development-fixture"]
        result = self.invoke("check", *mismatch, "--assembly", self.assembly, status=1)
        self.assertIn("revision", result.stderr)
        invalid = {**self.identity, "schema": self.identity["schema"] + 1}
        with replaced(self.manifest, json.dumps(invalid).encode()):
            result = self.invoke("sdk", "verify", *self.fixture, status=1)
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
