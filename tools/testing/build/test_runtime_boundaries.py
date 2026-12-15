"""Check generated Native target edges and the headers a real C consumer reads."""

from graphlib import CycleError, TopologicalSorter
import json
import re
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
CORE = ROOT / "core"
IO = ROOT / "io"
CLOCK = ROOT / "platform/clock_domain"
ARCH = ROOT / "arch"
LAYERS = {CORE: (CORE,), CLOCK: (CLOCK, CORE, ARCH)}
MEMORY = CORE / "include/nexus/core/memory.h"

PROJECT = """\
cmake_minimum_required(VERSION 3.31)
project(runtime_boundaries C ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS OFF)
set(NEXUS_TEST_SUPPORT ON CACHE BOOL "")
set(NEXUS_BUILD_TESTS OFF CACHE BOOL "")
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY
    "${Nexus_SOURCE_DIR}/tests/support/native/assemblies/native-empty.toml")
get_target_property(config Nexus::Config NEXUS_CONFIG_DIR)
file(WRITE "${CMAKE_BINARY_DIR}/config-path" "${config}")
"""


def require_paths(owner, paths, allowed):
    for path in paths:
        if not any(path.is_relative_to(base) for base in allowed):
            raise AssertionError(f"{owner} crosses its runtime boundary: {path}")


def closure(graph):
    reachable = {}
    for owner in TopologicalSorter(graph).static_order():
        deps = graph.get(owner, set())
        reachable[owner] = deps.union(*(reachable[dep] for dep in deps))
    return reachable


def command(*args):
    result = subprocess.run(args, text=True, timeout=120, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    if result.returncode:
        raise AssertionError(result.stdout)
    return result.stdout


def write_probes(source):
    rules = [PROJECT]
    probes, headers = {}, {}
    # A separate translation unit per header exposes guarded include cycles.
    for port, domain, visible in (("CoreTypes", CORE, (CORE,)),
                                  ("IOContract", IO, (CORE, IO)),
                                  ("ClockDomain", CLOCK, (CORE, CLOCK))):
        for header in sorted((domain / "include").rglob("*.h")):
            unit = source / f"include_{len(headers)}.c"
            relative = header.relative_to(domain / "include").as_posix()
            unit.write_text(f'#include "{relative}"\n')
            headers[unit] = (header, visible)
            name = "probe_memory" if header == MEMORY else "probe_" + port
            if name not in probes:
                probes[name] = {root / "include" for root in visible}
                rules.extend((f"add_library({name} STATIC)",
                              f"target_link_libraries({name} PRIVATE Nexus::{port})"))
            rules.append(f"target_sources({name} PRIVATE {unit.name})")
    # Only memory placement consumes generated configuration. The aggregate
    # exercises all Core implementation units, including optional mechanisms.
    rules.append("target_link_libraries(probe_memory PRIVATE Nexus::Config)")
    (source / "aggregate.c").write_text('#include "nexus/core/status.h"\n')
    probes["probe_core"] = {CORE / "include"}
    rules.extend(("add_library(probe_core STATIC aggregate.c)",
                  "target_link_libraries(probe_core PRIVATE Nexus::Core)"))
    (source / "types.c").write_text(
        "#include <stdbool.h>\n#include <stddef.h>\n#include <stdint.h>\n")
    rules.append("add_library(standard_types STATIC types.c)")
    (source / "CMakeLists.txt").write_text("\n".join(rules) + "\n")
    (source / "CMakeGraphVizOptions.cmake").write_text(
        "set(GRAPHVIZ_GENERATE_PER_TARGET FALSE)\nset(GRAPHVIZ_GENERATE_DEPENDERS FALSE)\n")
    return probes, headers


def target_model(build):
    """File API gives compile contexts but can linearize static library cycles."""
    reply = build / ".cmake/api/v1/reply"
    index, = reply.glob("codemodel-v2-*.json")
    config, = json.loads(index.read_bytes())["configurations"]
    targets = {ref["name"]: json.loads((reply / ref["jsonFile"]).read_bytes())
               for ref in config["targets"]}
    names = {row["id"]: name for name, row in targets.items()}
    graph = {name: {names[dep["id"]] for dep in row.get("dependencies", ())}
             for name, row in targets.items()}
    # The same CMake invocation emits declared link edges, including interfaces.
    dot = (build / "targets.dot").read_text()
    labels = dict(re.findall(r'"(node\d+)"\s*\[\s*label\s*=\s*"([^"\\]+)', dot))
    edges = re.findall(r'"(node\d+)"\s*->\s*"(node\d+)"', dot)
    if not edges or not {"nexus_core", "nexus_io_contract"} <= set(labels.values()):
        raise AssertionError("Missing CMake interface graph")
    for a, b in edges:
        graph.setdefault(labels[a], set()).add(labels[b])
        graph.setdefault(labels[b], set())
    return targets, closure(graph)


def dependencies(build):
    inputs = {}
    report = command("ninja", "-C", build, "-t", "deps")
    for block in report.strip().split("\n\n"):
        files = {(build / line.strip()).resolve() for line in block.splitlines()[1:]}
        for unit in (p for p in files if p.suffix == ".c"):
            inputs[unit] = files - {unit}
    return inputs


class RuntimeBoundaryTests(unittest.TestCase):
    def test_freertos_extensions_select_the_kernel_before_task_types(self):
        public = ROOT / "os/freertos/include"
        kernel = ROOT / "ext/freertos"
        includes = (ROOT / "tests/behavior/os/mpu_profile", public,
                    kernel / "include", kernel / "portable/GCC/ARM_CM3_MPU",
                    CORE / "include", ROOT / "os/include")
        with tempfile.TemporaryDirectory(prefix="kernel headers ") as folder:
            # A quoted lookup beside freertos.h can find the Nexus header
            # itself on a case-insensitive filesystem. Trap that search on Linux.
            shadow = Path(folder) / "FreeRTOS.h"
            shadow.write_text('#error "local header hides the kernel"\n')
            probe = Path(folder) / "consumer.c"
            for name in ("freertos.h", "freertos_stack.h", "freertos_mpu.h"):
                with self.subTest(header=name):
                    probe.write_bytes((public / "nexus/os" / name).read_bytes())
                    command("arm-none-eabi-gcc", "-std=c11", "-mcpu=cortex-m3",
                            "-mthumb", "-fsyntax-only", *("-I" + str(p) for p in includes),
                            probe)

    def test_runtime_target_and_compiler_dependencies(self):
        with tempfile.TemporaryDirectory(prefix="runtime edges ") as folder:
            source = Path(folder).resolve()
            build = source / "build"
            query = build / ".cmake/api/v1/query/codemodel-v2"
            query.parent.mkdir(parents=True)
            query.touch()
            probes, headers = write_probes(source)
            command("cmake", "-S", source, "-B", build, "-G", "Ninja",
                    f"--graphviz={build / 'targets.dot'}",
                    f"-DNexus_DIR={ROOT / 'cmake'}", f"-DPython3_EXECUTABLE={sys.executable}")
            generated = Path((build / "config-path").read_text())
            probes["probe_memory"].add(generated)
            targets, paths = target_model(build)
            owners = {name: (source / row["paths"]["source"]).resolve()
                      for name, row in targets.items()}
            self.assertLessEqual(LAYERS.keys(), set(owners.values()))
            self.assertLessEqual(probes.keys(), targets.keys())
            implementations = {"probe_core": (CORE,), "probe_ClockDomain": LAYERS[CLOCK]}
            units = {}
            for name, row in targets.items():
                owner = owners[name]
                includes = {Path(item["path"]) for group in row.get("compileGroups", ())
                            for item in group.get("includes", ())}
                linked = {owners[dep] for dep in paths[name] if dep in owners}
                if name in probes:
                    # The value and I/O contract probes are header-only.
                    require_paths(name, linked, implementations.get(name, ()))
                    self.assertEqual(includes, probes[name], name)
                if owner in LAYERS:
                    allowed = LAYERS[owner]
                    require_paths(name, linked, allowed)
                    require_paths(name, includes, (*allowed, generated))
                    for item in row["sources"]:
                        if item["path"].endswith(".c"):
                            unit = (source / item["path"]).resolve()
                            require_paths(name, [unit], (owner,))
                            units[unit] = allowed
            self.assertTrue(units)
            command("cmake", "--build", build, "--parallel", "2", "--target",
                    *probes, "standard_types")
            inputs = dependencies(build)
            for unit, allowed in units.items():
                require_paths(unit, (p for p in inputs[unit] if p.is_relative_to(ROOT)), allowed)
            public = {}
            for unit, (header, visible) in headers.items():
                files = inputs[unit] - inputs[source / "types.c"]
                self.assertIn(header, files)
                if header == MEMORY:
                    files.remove(generated / "nexus_config.h")
                require_paths(header, files, [root / "include" for root in visible])
                public[header] = files - {header}
            closure(public)

    def test_rejects_reverse_paths_and_indirect_cycles(self):
        for owner, path in ((CORE, ARCH / "include"), (CORE, IO),
                            (CLOCK, ROOT / "cmake/platform"), (CLOCK, ROOT / "components")):
            with self.subTest(owner=owner), self.assertRaisesRegex(AssertionError, "boundary"):
                require_paths(owner, [path], LAYERS[owner])
        with self.assertRaises(CycleError):
            closure({CORE: {IO}, IO: {CLOCK}, CLOCK: {CORE}})


if __name__ == "__main__":
    unittest.main()
