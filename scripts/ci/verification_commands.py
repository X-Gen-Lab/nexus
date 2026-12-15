"""Translate reviewed workers into offline argv for the repository checkout."""

import os
from pathlib import Path
import re
import shutil
import sys

from scripts.ci.verification_impact import git
from scripts.ci.verification_reports import ARM_SCOPES
from tools.configure.metadata import load_policy
from tools.evidence.common import sha256_value
from tools.testing.run_tool_tests import CI_SUITES


def _python(*args):
    return [sys.executable, "-B", *args]


def _sdk(root, jobs):
    version = load_policy(root)["semantic_version"]
    head = git(root, "rev-parse", "HEAD").decode().strip()
    folder = "build/quality/sdk-consumers"
    wheel = f"build/wheels/nexus_tooling-{version}-py3-none-any.whl"
    return [
        _python("scripts/ci/sdk_consumers.py", "--all", "--head", head,
                "--output", folder),
        _python("-I", "-m", "pip", "wheel", "--no-index", "--no-deps",
                "--no-build-isolation", "--no-cache-dir", "-w",
                "build/wheels", "."),
        _python("scripts/ci/robot_consumer.py", "--sdk-archive",
                f"{folder}/nexus-source-sdk-{version}.tar.gz",
                "--wheel", wheel, "--expected-revision", head, "--output",
                "build/quality/robot", "--workers", str(min(2, jobs))),
    ]


def _hosted(root, reports, jobs):
    from scripts.ci.qualification.receipts import hosted_reports

    if (not reports or len(reports) != len(set(reports))
            or not set(reports) <= set(hosted_reports(root))):
        raise ValueError("expected distinct hosted profiles from this checkout")
    sdk = os.getenv("IDF_PATH")
    compiler = shutil.which("riscv32-esp-elf-gcc")
    if (not sdk or not os.getenv("IDF_TOOLS_PATH") or not compiler or
            os.getenv("IDF_COMPONENT_MANAGER") != "0"):
        raise ValueError("activate the pinned offline ESP-IDF environment")
    python = (str(Path(os.environ["IDF_PYTHON_ENV_PATH"]) / "bin/python")
              if os.getenv("IDF_PYTHON_ENV_PATH") else sys.executable)
    tools = str(root / "build/esp-hosted/tools-esp-idf.json")
    result = [
        [python, "-B", "-m", "pip", "check"],
        [python, "-B", "tools/testing/run_tool_tests.py", "--suite", "esp-idf", "--report", tools],
        [python, "-B", "tools/esp_idf/identity.py", "--sdk", sdk,
         "--archives", "--compiler", compiler],
    ]
    project = root / "tests/integration/esp_idf"
    for report in reports:
        out = (root / "build" / report).parent
        target = out.parent.name
        assembly = root / "boards/espressif" / target / (out.name + ".toml")
        defaults = ([f"-DSDKCONFIG_DEFAULTS={project / 'psram.defaults'}"]
                    if out.name == "psram" else [])
        result.extend([
            ["cmake", "-S", str(project), "-B", str(out), "-G", "Ninja",
             f"-DIDF_TARGET={target}", f"-DSDKCONFIG={out / 'sdkconfig'}",
             *defaults, f"-DNEXUS_ROOT={root}", f"-DNEXUS_ASSEMBLY={assembly}"],
            ["cmake", "--build", str(out), "--parallel", str(jobs)],
            [python, "-B", "scripts/ci/esp_hosted.py", "--budget", "--build",
             str(out), "--target", target, "--root", str(root), "--assembly",
             str(assembly), "--tool-report", tools, "--output", str(out / "report.json")],
        ])
    return result


def _arm(root, reports, jobs):
    scripts = {"arch-compiler": "arch_compile",
               "cache-control": "cache_control_compile"}
    result = []
    for report in reports:
        kind = Path(report).parent.name
        if kind not in ARM_SCOPES:
            raise ValueError("unknown target runner " + kind)
        script = scripts.get(kind, kind.replace("-", "_"))
        args = []
        if kind in ("arch-compiler", "cortex-runtime"):
            args.extend(("--root", str(root)))
        if kind in ("arch-compiler", "cortex-runtime", "stm32f4-devices",
                    "os-threadx", "os-mpu", "os-secure-runtime"):
            args.extend(("--compiler", "arm-none-eabi-gcc"))
        if kind == "stm32f4-devices":
            args.extend(("--jobs", str(min(2, jobs))))
        result.append(_python(f"scripts/ci/{script}.py", *args,
                              "--output", "build/" + kind))
    if not result:
        raise ValueError("empty target worker")
    return result


def commands(root: Path, output: Path, row: dict, jobs: int) -> list[list[str]]:
    """Use only the built-in worker entry points after plan reconciliation."""
    if type(jobs) is not int or jobs < 1 or not output.is_absolute():
        raise ValueError("expected positive jobs and an absolute run directory")
    name = row["id"]
    if name == "style":
        message = str(output / "commit-message")
        prefix = os.getenv("NEXUS_ACTIONLINT_TEST_PREFIX")
        lint = _python("scripts/ci/lint_workflows.py", "--staged")
        if prefix:
            lint.extend(["--tool-prefix", prefix])
        return [["git", "log", "-1", "--format=%B", "--output=" + message],
                _python("-m", "pre_commit", "run", "nexus-commit-message",
                        "--hook-stage", "commit-msg", "--commit-msg-filename", message),
                lint, _python("scripts/ci/style_gate.py", "--all", "--base-ref",
                              row.get("base_ref", "HEAD^"),
                              "--report", "build/quality/style-gate.json")]
    if name == "docs":
        prefix = os.getenv("NEXUS_DOCS_TOOL_PREFIX")
        if not prefix or not Path(prefix).is_absolute():
            raise ValueError("set an absolute NEXUS_DOCS_TOOL_PREFIX")
        cli = [str(Path(prefix) / "venv/bin/python"), "-B",
               "tools/documentation/cli.py"]
        return [[*cli, "test", "--tool-prefix", prefix,
                 "--report", "build/quality/docs-tests.json"],
                [*cli, "build", "--tool-prefix", prefix, "--mode", "verify",
                 "--language", "all", "--output", "build/documentation"]]
    if name == "tools":
        doctor = _python("tools/dev/dev.py", "doctor", "--target", "contracts")
        result = [doctor]
        suites = [Path(path).stem.removeprefix("tools-")
                  for path in row["reports"]]
        if sorted(suites) != sorted(CI_SUITES):
            raise ValueError("expected one report per tool domain")
        for suite in suites:
            if suite == "integration":
                result.append(_python("tools/maintenance/compatibility.py"))
            result.append(_python("tools/testing/run_tool_tests.py", "--suite",
                                  suite, "--jobs", str(jobs), "--report",
                                  f"build/quality/tools-{suite}.json"))
        return result
    if name == "sdk":
        return _sdk(root, jobs)
    if name in ("tidy", "cppcheck"):
        tool = "clang-tidy-14" if name == "tidy" else "cppcheck"
        report = "clang-tidy" if name == "tidy" else "cppcheck"
        return [_python("scripts/ci/quality_tools.py", name, "--build-dir",
                        "build/native-debug", "--tool", tool, "--parallel",
                        str(min(4, jobs)), "--report",
                        f"build/quality/{report}.txt")]
    if name in ("native-debug", "native-release", "native-asan", "native-tsan"):
        preset = ["--preset", name]
        dev = "tools/dev/dev.py"
        test = "scripts/ci/native_contracts.py"
        configure = _python(dev, "configure", *preset)
        if name == "native-debug" and row.get("profile") == "developer":
            build = _python(dev, "build", *preset, "--parallel", str(jobs))
            return [configure, build, _python(test, *preset)]
        return [configure, _python("scripts/ci/native_build.py", *preset,
                                   "--shards", "4", "--parallel", str(jobs)),
                _python(test, "--require-build-schedule", *preset)]
    if name in ("arch", "threadx", "os-security"):
        return _arm(root, row["reports"], jobs)
    if name == "esp-hosted":
        return _hosted(root, row["reports"], jobs)
    if name == "arm-empty":
        profile = ["--profile", "fast"] if "assemblies" in row else []
        return [_python("scripts/ci/verification.py", "arm", "--output",
                        str(output / "arm-empty"), *profile)]
    if row.get("cases") and re.fullmatch(
            r"(provider|arm|feature)-[1-9][0-9]*", name):
        if jobs < 4:
            raise ValueError("assembly commands require four build jobs")
        destination = output / ("assemblies-" + name)
        args = ["--chunk", name, "--output", str(destination)]
        return [_python("scripts/ci/assembly_chunks.py", "run", *args,
                        "--digest", sha256_value(row["assembly"])),
                _python("scripts/ci/assembly_evidence.py", *args)]
    raise ValueError("unknown verification worker " + name)
