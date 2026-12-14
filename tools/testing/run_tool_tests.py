#!/usr/bin/env python3
"""Run real tool tests and reject empty, incomplete or skipped execution."""

import argparse
import ast
import json
import os
from pathlib import Path
import sys
from time import perf_counter
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
SUITES = {"testing": "tools/testing", "configure": "tools/configure/tests",
          "ci": "scripts/ci"}
# Full CI additionally owns standalone SDK/build contracts and the kernel overlay.
CI_SUITES = {**SUITES, "integration": "tests/integration",
             "freertos": "os/freertos"}
SCOPE_POLICY = {"tools/testing/run_tool_tests.py", "tools/dev/change_paths.py",
                "scripts/ci/tdd_gate.py"}
SDK_TOOLS = {"cmake/package/package_source_sdk.py",
             "cmake/package/verify_consumers.py"}
SDK_FIXTURE_SUFFIXES = {".c", ".h", ".toml", ".json"}
CMAKE_ROOTS = ("cmake/", "integrations/")
FIRMWARE_ROOTS = ("core/", "arch/", "os/", "io/", "soc/", "boards/",
                  "components/", "platform/", "drivers/", "tests/")
POLICY_TESTS = ("tools/testing/execution/test_tool_runner.py",
                "tools/testing/execution/test_tdd_gate.py",
                "tools/testing/execution/test_tdd_preflight.py",
                "tools/testing/execution/test_staged_execution.py")
ASSEMBLY_TESTS = ("scripts/ci/test_platform_ci.py",
                  "scripts/ci/test_assembly_chunks.py",
                  "scripts/ci/test_declared_io_assemblies.py")
INSTALLER_TESTS = ("scripts/ci/test_install_dev_tools.py",
                   "scripts/ci/test_cmake_format.py")
CMAKE_TESTS = ("tools/testing/build/test_cmake_helpers.py",
               "tools/testing/build/test_core_ports.py",
               "tools/testing/build/test_component_ports.py",
               "tools/testing/build/test_ip_engines.py",
               "tools/testing/build/test_runtime_boundaries.py",
               "tools/testing/execution/test_timebase_bridge.py",
               "tools/testing/build/test_io_source_selection.py",
               "tools/configure/tests/emission/test_incremental_consumer.py")
LAUNCHER_TESTS = CMAKE_TESTS + ("tools/testing/build/test_target_policy_boundaries.py",)
FIRMWARE_RESOURCE_TESTS = ("tests/integration/resources/test_build_artifacts.py",
                           "tests/integration/resources/test_measurement_resources.py")
IMAGE_CONSUMERS = FIRMWARE_RESOURCE_TESTS + (
    "tests/integration/resources/test_image_manifest.py",
    "tests/integration/sdk/test_build_system.py",
    "tests/integration/sdk/test_runtime_sdk.py",
    "tools/testing/execution/test_installed_tooling.py",
)
FACT_TESTS = ("tools/testing/build/test_build_impact.py",
              "tools/configure/tests/resources/peripherals/test_resource_graph.py")
DEVELOPMENT_INPUTS = {
    "dependencies/environment.lock.json", "dependencies/environment-tools.txt",
    "dependencies/development-tools.txt",
    "dependencies/python-tools-linux-cp311.lock.json",
    "dependencies/python-tools-linux-cp311.txt",
    "dependencies/python-tools-linux-cp312.lock.json",
    "dependencies/python-tools-linux-cp312.txt",
}
NAMESPACE_TESTS = {
    "tools/configure": "tools/configure/tests",
    "tools/dev": "tools/testing", "tools/testing": "tools/testing",
    "tools/maintenance": "tools/testing", "tools/evidence": "tools/testing",
    "tools/measurement": "tools/testing", "tools/hil": "tools/testing",
    "scripts/ci": "scripts/ci", "scripts/tools": "scripts/ci",
    "scripts/setup": "scripts/ci",
}
COMMIT_ALIASES = {
    **dict.fromkeys(("pyproject.toml", "tools/nexus_tooling/cli.py",
                     "tools/nexus_tooling/sdk.py",
                     "tools/nexus_tooling/packaging/recipe.py"), (
        "tools/testing/execution/test_installed_tooling.py",
        "tools/testing/execution/test_host_dependencies.py",
    )),
    "tests/CMakeLists.txt": LAUNCHER_TESTS,
    "cmake/platform/Options.cmake": LAUNCHER_TESTS,
    **dict.fromkeys(("cmake/Nexus.cmake", "cmake/platform/CMakeLists.txt",
                     "cmake/platform/BuildProfile.cmake", "cmake/platform/Firmware.cmake",
                     "cmake/platform/FinalizeFirmware.cmake", "cmake/platform/RecheckFirmware.cmake",
                     "cmake/platform/Configure.cmake", "cmake/platform/Runtime.cmake",
                     "os/freertos/CMakeLists.txt"),
                    CMAKE_TESTS + IMAGE_CONSUMERS),
    **dict.fromkeys(("tools/measurement/build_profile.py", "tools/measurement/artifacts.py"),
                    IMAGE_CONSUMERS),
    **dict.fromkeys(SCOPE_POLICY, POLICY_TESTS),
    **dict.fromkeys(("tools/nexus_tooling/__init__.py",
                     "tools/nexus_tooling/vendor_source.py",
                     "tools/nexus_tooling/vendor_import_identity.py"), (
        "tools/testing/execution/test_installed_tooling.py",
        "scripts/ci/test_verify_vendor_source.py",
        "scripts/ci/test_sdk_consumers.py",
        "tools/configure/tests/resources/peripherals/test_generator_scope.py",
        "tools/testing/sdk/test_sdk_import_set.py",
    )),
    "AGENTS.md": POLICY_TESTS + INSTALLER_TESTS,
    ".pre-commit-config.yaml": POLICY_TESTS + INSTALLER_TESTS,
    ".gersemirc": INSTALLER_TESTS,
    "scripts/ci/check_commit_message.py": ("scripts/ci/test_commit_message.py",),
    ".editorconfig": ("scripts/ci/test_format_tool.py",
                       "scripts/ci/test_cmake_format.py"),
    ".github/security/trufflehog.json": ("tools/testing/execution/test_secret_scan.py",),
    "docs/development/coding-standards.md": (
        "scripts/ci/test_comment_style.py", "scripts/ci/test_cmake_format.py"),
    "tools/dev/dev.py": ("tools/testing/execution/test_dev.py",
                         "tools/testing/execution/test_installed_tooling.py",
                         "tools/testing/execution/test_dev_efficiency.py",
                         "tools/testing/build/test_build_workflow.py"),
    "tools/dev/presets.py": ("tools/testing/build/test_build_workflow.py",
                             "tools/testing/execution/test_tdd_gate.py",
                             "tools/testing/sdk/test_sdk_verification_call.py"),
    "tools/dev/process.py": ("tools/testing/build/test_build_workflow.py",
                             "tools/testing/measurement/test_process_resources.py",
                             "tools/testing/execution/test_module_workers.py"),
    "tools/testing/run_tool_tests.py": POLICY_TESTS + ("tools/testing/execution/test_module_workers.py",),
    "cmake/package/verify_consumers.py": ("tools/testing/sdk/test_sdk_verification_call.py",),
    "tools/dev/timings.py": ("tools/testing/execution/test_dev_timings.py",),
    "tools/dev/projects.py": ("tools/testing/sdk/test_dev_projects.py",),
    **dict.fromkeys(("tools/measurement/resources.py", "tools/measurement/build_resources.py"),
                    IMAGE_CONSUMERS),
    "tools/measurement/elf.py": IMAGE_CONSUMERS + ("tests/integration/resources/test_image_artifacts.py",),
    "tools/testing/arm_links.py": ("tools/testing/execution/test_affected_arm_links.py",
                                  "tools/testing/execution/test_tdd_gate.py"),
    "scripts/ci/assembly_chunks.py": ASSEMBLY_TESTS,
    "scripts/ci/reference_matrix.py": ("scripts/ci/test_platform_ci.py",),
    "tests/cmake/GooglePlan.cmake": ("tools/testing/build/test_google_plan.py",),
    "tools/measurement/compare.py": ("tests/integration/resources/test_measurement_compare.py",),
    "tools/maintenance/capabilities.py": (
        "tools/testing/execution/test_maintenance.py",
        "tools/testing/execution/test_support_selection.py"),
    "tests/integration/providers/external_provider/provider/nexus-soc.json": (
        "tools/configure/tests/schema/test_external_package.py",),
    "cmake/package/package_source_sdk.py": (
        "tools/testing/sdk/test_sdk_profile_policy.py",
        "tools/testing/sdk/test_sdk_export_ownership.py"),
    "tools/configure/coupled_assembly.py": (
        "tools/configure/tests/resources/clocks/test_power_stage_domains.py",
        "tools/configure/tests/resources/clocks/test_power_stage.py",
        "tools/configure/tests/emission/test_bindings.py",
        "tools/configure/tests/resources/peripherals/test_controller_integration.py",
        "tools/configure/tests/resources/peripherals/test_device_graph_stage.py",
        "tools/configure/tests/ir/test_static_ir.py",
        "tools/configure/tests/emission/test_static_calls.py",
        "tools/configure/tests/resources/peripherals/test_platform_lifecycle.py",
        "tools/configure/tests/emission/test_factory_includes.py",
        "tools/configure/tests/emission/test_factory_features.py",
        "tools/configure/tests/ir/test_ir_unification.py",
        "tools/configure/tests/emission/test_runtime.py",
        "tools/configure/tests/emission/test_header_projection.py"),
}


def changed_suites(names):
    """Conservatively select affected complete tool domains, including deletes."""
    from tools.dev.change_paths import behavioral
    selected = set()
    for name in names:
        if not behavioral(name):
            continue
        if name in SCOPE_POLICY or name.startswith("tools/nexus_tooling/"):
            return tuple(SUITES)
        if (name in SDK_TOOLS or
                (name.startswith("cmake/package/verification/")
                 and Path(name).suffix in SDK_FIXTURE_SUFFIXES)):
            # Both domains import canonical SDK consumers. Build rules and
            # unknown fixture kinds retain the broad CMake policy below.
            selected.update(("testing", "configure"))
        elif name.startswith((".github/", "scripts/ci/")):
            selected.update(("ci", "testing"))
        elif name.startswith("tools/configure/"):
            selected.update(("configure", "testing"))
        elif (name.startswith((*CMAKE_ROOTS, "dependencies/", "scripts/setup/"))
              or name in {"CMakeLists.txt", "CMakePresets.json", "AGENTS.md",
                          ".pre-commit-config.yaml"}):
            return tuple(SUITES)
        elif name.startswith(FIRMWARE_ROOTS):
            suffix = Path(name).suffix.lower()
            if suffix in {".c", ".s", ".cpp", ".cc"}:
                # Native Google contracts always execute. MCU compilation uses
                # the explicit ARM fixtures, not an inferred path matrix.
                continue
            if suffix in {".h", ".hpp", ".inc", ".json", ".toml"}:
                selected.update(("testing", "configure"))
            elif name.startswith("tests/") and suffix == ".py":
                selected.add("testing")
            else:
                return tuple(SUITES)
        elif name.startswith("tools/"):
            selected.add("testing")
        elif behavioral(name):
            return tuple(SUITES)
    return tuple(suite for suite in SUITES if suite in selected)


def module_domain(name):
    path = Path(name)
    if (path.is_absolute() or path.as_posix() != name
            or not path.name.startswith("test_") or path.suffix != ".py"
            or not path.stem.isidentifier()):
        return None
    for suite, directory in CI_SUITES.items():
        if path.is_relative_to(directory):
            relative = path.relative_to(directory)
            if all(part.isidentifier() for part in relative.parts[:-1]):
                return suite
    return None


def package_directories(directory, path):
    """Yield the declared package parents between a domain and its module."""
    relative = path.relative_to(directory)
    return (directory.joinpath(*relative.parts[:depth])
            for depth in range(1, len(relative.parts)))


def module_source(suite, name):
    """Require a canonical module below its explicit discovery domain."""
    directory = ROOT / CI_SUITES[suite]
    source = ROOT / name
    if (module_domain(name) != suite or not source.is_file()
            or source.resolve() != source):
        raise ValueError("Select existing test modules from one tool domain")
    if any(not (package / "__init__.py").is_file()
           for package in package_directories(directory, source)):
        raise ValueError("Nested test modules require explicit packages")
    return source


def discover_modules(suite):
    """List independent modules, deferring executable package setup to unittest."""
    directory = ROOT / CI_SUITES[suite]
    for path in directory.rglob("__init__.py"):
        packages = tuple(package_directories(directory, path))
        if not packages or not all(package.name.isidentifier()
                and (package / "__init__.py").is_file() for package in packages):
            continue
        try:
            statements = ast.parse(path.read_text()).body
        except SyntaxError:
            return None
        if any(not (isinstance(statement, ast.Expr)
                    and isinstance(statement.value, ast.Constant)
                    and isinstance(statement.value.value, str))
               for statement in statements):
            return None
    selected = []
    for path in sorted(directory.rglob("test_*.py")):
        if all((package / "__init__.py").is_file()
               for package in package_directories(directory, path)):
            name = path.relative_to(ROOT).as_posix()
            module_source(suite, name)
            selected.append(name)
    return tuple(selected)


def commit_tool_plan(names):
    """Select complete modules; absent coverage keeps its full-domain fallback."""
    from tools.dev.change_paths import path_role
    plan = {}
    discovered = {}

    def add(files):
        for name in files:
            suite = module_domain(name)
            if suite is None:
                return False
            try:
                module_source(suite, name)
            except ValueError:
                return False
        for name in files:
            suite = module_domain(name)
            if suite not in plan:
                plan[suite] = set()
            if plan[suite] is not None:
                plan[suite].add(name)
        return True

    def fallback(name, files=()):
        domains = set(changed_suites([name]))
        domains.update(domain for path in files
                       if (domain := module_domain(path)) is not None)
        for suite in domains:
            plan[suite] = None

    for name in names:
        role = path_role(name)
        if role == "documentation":
            continue
        if name == "tests/integration/assemblies/gd32_freertos_gpio/verify.py":
            if not add((Path(name).with_name("test_selection.py").as_posix(),)):
                plan["integration"] = None
        # The isolated CTest fixture imports provenance without a configurator.
        if name == "tools/dev/provenance.py" and not add(("scripts/ci/test_platform_ci.py",)):
            plan["ci"] = None
        # Keep the full host fallback for shared evidence code. Firmware
        # consumers exercise the same checks against real ELF and SDK bytes.
        if name in {"tools/evidence/identity.py", "tools/evidence/common.py",
                    "tools/dev/process.py", "tools/dev/provenance.py"}:
            if not add(IMAGE_CONSUMERS):
                fallback(name, IMAGE_CONSUMERS)
        files = COMMIT_ALIASES.get(name)
        if files is None and role == "behavior-test":
            continue
        if not (ROOT / name).is_file():
            domain = module_domain(name)
            if domain is not None:
                plan[domain] = None
            else:
                fallback(name, files or ())
            continue
        domain = module_domain(name)
        if files is None and name.startswith((
                "components/devices/tmp117/src/", "cmake/package/verification/device_tmp117/",
                "cmake/package/verification/image_window/")):
            files = ("tools/testing/sdk/test_sdk_device_image_policy.py",)
        if files is None and domain is not None:
            if add((name,)):
                continue
            plan[domain] = None
            continue
        if files is None and name in DEVELOPMENT_INPUTS:
            files = INSTALLER_TESTS
        cmake_input = (Path(name).name == "CMakeLists.txt" or
                       Path(name).suffix == ".cmake" or name.endswith(".cmake.in"))
        if files is None and ((cmake_input and
                name.startswith((*CMAKE_ROOTS, *FIRMWARE_ROOTS))) or
                name in {"CMakeLists.txt", "CMakePresets.json", "CMakeUserPresets.json"}
                or name.startswith("cmake/presets/")):
            files = CMAKE_TESTS
        if files is None and name.startswith(FIRMWARE_ROOTS):
            suffix = Path(name).suffix.lower()
            if suffix in {".h", ".hpp", ".inc"} or (
                    suffix in {".json", ".toml"} and
                    name.startswith(("soc/", "boards/", "tests/support/native/"))):
                files = FACT_TESTS
                if name.startswith("boards/"):
                    from tools.configure.tests import BOARD_FACT_CONTRACTS
                    files += tuple(f"{SUITES['configure']}/{module}"
                                   for module, inputs in BOARD_FACT_CONTRACTS.items()
                                   if name in inputs)
        if (files is None and name.startswith(".github/workflows/")
                and Path(name).suffix in {".yml", ".yaml"}):
            files = ASSEMBLY_TESTS + ("scripts/ci/test_lint_workflows.py",
                                      "scripts/ci/test_action_pins.py",
                                      "scripts/ci/test_native_cache.py")
        directory = NAMESPACE_TESTS.get(Path(name).parent.as_posix())
        if files is None and directory is not None and Path(name).suffix == ".py":
            domain = next((suite for suite, path in CI_SUITES.items()
                           if path == directory), None)
            if domain is not None and domain not in discovered:
                discovered[domain] = discover_modules(domain)
            matches = tuple(module for module in discovered.get(domain) or ()
                            if Path(module).name == "test_" + Path(name).stem + ".py")
            files = matches if len(matches) == 1 else ()
        # Even a narrow alias can introduce a cross-domain import cycle.
        if files and name.endswith(".py") and module_domain(name) is None:
            files = (*files, "tools/testing/execution/test_host_dependencies.py")
        if files and add(files):
            continue
        fallback(name, files or ())
    return {suite: None if plan[suite] is None else tuple(sorted(plan[suite]))
            for suite in CI_SUITES if suite in plan}


class TimedResult(unittest.TextTestResult):
    """Retain ten observed case durations in the existing unittest result."""

    def __init__(self, *arguments, record_cases=False, **keywords):
        super().__init__(*arguments, **keywords)
        self.slowest_tests = []
        self.case_ids = [] if record_cases else None

    def startTest(self, test):
        if self.case_ids is not None:
            self.case_ids.append(test.id())
        super().startTest(test)
        self._started = perf_counter()

    def stopTest(self, test):
        self.slowest_tests.append({
            "test": str(test), "duration_seconds": perf_counter() - self._started})
        self.slowest_tests.sort(key=lambda item: item["duration_seconds"],
                                reverse=True)
        del self.slowest_tests[10:]
        super().stopTest(test)


def complete_counts(record):
    """Check the counts shared by full tool and documentation receipts."""
    counts = ("discovered", "executed", "skipped", "failures", "errors",
              "expected_failures", "unexpected_successes")
    return (all(type(record.get(name)) is int for name in counts)
            and record["discovered"] == record["executed"] > 0
            and all(record[name] == 0 for name in counts[2:]))


def execute(suite, files=None):
    """Return actual runner counts; loading or skipping tests is not a pass."""
    if suite not in CI_SUITES:
        raise ValueError("Unknown maintained tool scope")
    return execute_directory(ROOT / CI_SUITES[suite], suite, files=files)


def execute_directory(directory, suite, *, files=None, record_cases=False,
                      allow_empty_module=False):
    """Use the same admission for documentation's separate locked environment."""
    started = perf_counter()
    loader = unittest.TestLoader()
    if files is None:
        tests = loader.discover(str(directory), pattern="test_*.py")
    else:
        selected = sorted(set(files))
        if not selected:
            raise ValueError("Select existing test modules from one tool domain")
        sources = [module_source(suite, name) for name in selected]
        if str(directory) not in sys.path:
            sys.path.insert(0, str(directory))
        tests = unittest.TestSuite()
        for source in sources:
            name = ".".join(source.relative_to(directory).with_suffix("").parts)
            cases = loader.loadTestsFromName(name)
            module = sys.modules.get(name)
            if module is not None and Path(module.__file__).resolve() != source:
                raise ValueError("Test module was imported from another domain")
            tests.addTests(cases)
    expected = tests.countTestCases()
    if expected == 0 and not allow_empty_module:
        raise ValueError("Tool suite discovers zero tests")
    def result_class(*args, **kwargs):
        return TimedResult(*args, record_cases=record_cases, **kwargs)

    result = unittest.TextTestRunner(verbosity=1, failfast=True,
                                     resultclass=result_class).run(tests)
    record = {"suite": suite, "discovered": expected,
              "executed": result.testsRun, "skipped": len(result.skipped),
              "failures": len(result.failures), "errors": len(result.errors),
              "expected_failures": len(result.expectedFailures),
              "unexpected_successes": len(result.unexpectedSuccesses),
              "slowest_tests": result.slowest_tests,
              "duration_seconds": perf_counter() - started,
              "scope": "full-tool-domain" if files is None else "commit-tools",
              "qualification": False}
    if files is not None:
        record["files"] = selected
    if (not result.wasSuccessful() or result.testsRun != expected
            or result.skipped or result.expectedFailures):
        raise ValueError("Tool suite did not completely pass: " + json.dumps(record))
    if record_cases:
        record["case_ids"] = result.case_ids
    return {**record, "status": "passed"}


def run_modules(suite, files, jobs):
    """Validate the complete selection before starting isolated workers."""
    from tools.testing.module_workers import run
    started = perf_counter()
    if files is None:
        selected = discover_modules(suite)
        if selected is None:
            record = execute(suite)
            record["duration_seconds"] = perf_counter() - started
            return record
    else:
        selected = sorted(set(files))
    if not selected:
        raise ValueError("Select existing test modules from one tool domain")
    for name in selected:
        module_source(suite, name)
    record = run(suite, selected, jobs, root=ROOT,
                 directory=CI_SUITES[suite], full=files is None)
    record["duration_seconds"] = perf_counter() - started
    return record


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--suite", choices=tuple(CI_SUITES), required=True)
    parser.add_argument("--report", type=Path, required=True)
    parser.add_argument("--files", nargs="+",
                        help="run complete named modules as commit-tools")
    parser.add_argument("--jobs", type=int, default=os.getenv("NEXUS_TOOL_JOBS"),
                        help="maximum isolated module workers within the build budget")
    args = parser.parse_args(arguments)
    args.report.unlink(missing_ok=True)
    try:
        from tools.dev.process import parallel_jobs
        jobs = parallel_jobs(os.environ, requested=args.jobs)
        record = run_modules(args.suite, args.files, jobs)
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(record, indent=2) + "\n")
    except (ValueError, OSError) as error:
        print(f"Tool test execution rejected: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
