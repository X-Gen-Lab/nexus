"""Check the individual software targets and negative probes behind ARM summaries."""

from pathlib import Path
import sys

from tools.evidence.common import load_json, regular_file, sha256_value, stream_digest

# The standalone target runners use sibling imports when invoked as scripts.
ROOT = Path(__file__).resolve().parents[3]
if str(ROOT / "scripts/ci") not in sys.path:
    sys.path.insert(0, str(ROOT / "scripts/ci"))

from scripts.ci import (arch_compile, cortex_runtime, os_mpu, os_profiles, os_resources,
                        os_secure_runtime, os_threadx, os_wait_cost, stm32_memory, stm32f4_devices)

MATRICES = {
    "cortex-runtime": (cortex_runtime.matrix, "runtime_link_passed",
                       "configure build undefined symbols disassembly attributes"),
    "os-profiles": (os_profiles.matrix, "kernel_profile_link_passed",
                    "configure build undefined symbols disassembly attributes resources"),
    "os-resources": (os_resources.matrix, "resource_and_instruction_passed",
                     "configure build undefined symbols size disassembly"),
    "os-mpu": (os_mpu.matrix, "real_mpu_port_link_passed",
               "configure build undefined symbols sections extract-protected-data "
               "disassembly tick-input-section"),
    "os-secure-runtime": (os_secure_runtime.matrix, "real_cmse_split_image_link_passed",
                          "secure-configure secure-build secure-undefined secure-symbols "
                          "secure-disassembly nsc-section real-import context-helper-audit "
                          "nonsecure-configure nonsecure-build nonsecure-undefined "
                          "nonsecure-symbols nonsecure-disassembly"),
    "os-threadx": (os_threadx.matrix, "arm_link_passed", "configure build symbols tick-entry"),
    "os-wait-cost": (os_wait_cost.matrix, None, "link size symbols undefined disassembly attributes"),
}


def _plan(kind):
    """Use the declared target matrices. Command labels identify distinct checks within each."""
    positive, negative, commands, refusals = {}, {}, {}, {}
    field = "variants"
    if kind not in ("os-threadx", "os-secure-runtime", "os-mpu", "stm32f4-devices"):
        tools = ["gcc", "nm", "objdump", "readelf"]
        if kind in ("os-profiles", "os-resources", "os-wait-cost"):
            tools.append("size")
        if kind in ("os-profiles", "os-resources", "stm32-memory"):
            tools.extend(("cmake", "ninja", "python"))
        commands.update({tool + "-version": 0 for tool in tools})

    def add(name, flags, /, **identity):
        if name in positive:
            raise ValueError("duplicate declared profile " + name)
        positive[name] = identity
        commands.update({name + "-" + flag: 0 for flag in flags.split()})

    if kind in MATRICES:
        matrix, status, flags = MATRICES[kind]
        for item in matrix():
            name = item["name"]
            if item.get("expected_rejection") or item.get("rejection"):
                negative[name] = {}
                target = refusals if kind == "os-profiles" else commands
                target[name + "-configure"] = 0
                target[name + "-expected-rejection"] = 1
                continue
            if kind == "os-wait-cost":
                field = "rows"
                commands[item["facts"]["cpu"]["arch"] + "-macros"] = 0
                add(name, flags, **{k: v for k, v in item.items() if k != "name"})
                continue
            identity = dict(status=status, physical_status="not_executed")
            extra = ""
            if kind == "os-threadx":
                identity.update(item)
                if item["port"] == "cortex_m3":
                    extra = " stack-entry context-restore"
            elif kind != "os-secure-runtime":
                identity["kernel_port"] = item["profile"]["irq"]["kernel_port"]
                if kind != "os-mpu":
                    identity["cpu"] = item["facts"]["cpu"]["arch"]
                if kind == "cortex-runtime":
                    identity["backend"] = item["backend"]
                    if item["facts"]["cpu"]["security"] == "secure":
                        extra = " arm_cmse libgcc"
                elif kind != "os-mpu":
                    identity["profile"] = item["kernel"]["profile"]
                    if kind == "os-resources":
                        identity["optimization"] = item["optimization"]
            add(name, flags + extra, **identity)
        if kind == "os-mpu":
            negative["missing-idle-provider"] = {}
            commands.update({"missing-idle-configure": 0, "missing-idle-link": 1})
    elif kind == "stm32-memory":
        for name, (part, selected) in stm32_memory.VARIANTS.items():
            step = "actual-disassembly" if selected else "SystemInit-preprocessor"
            add(name, "configure build " + step, part=part, selected=selected, status="passed")
        negative = dict.fromkeys(("budget_tamper", "authored_budget_overflow",
                                  "unselected_linker_section"), {})
        commands.update({"ccm-budget-refusal": 1, "ccm-authored-budget-configure": 0,
                         "ccm-authored-budget-build": 1, "ccm-unselected-configure": 0,
                         "ccm-unselected-link": 1})
    elif kind == "stm32f4-devices":
        field = "profiles"
        catalog = stm32f4_devices.find_package(ROOT, "stm32f4").fact("device_catalog")
        for item in stm32f4_devices.select_profiles(load_json(catalog), ()):
            add(item["define"], "", status="compile_link_passed")
        commands["compiler-version"] = 0
    elif kind == "cache-control":
        field = "profiles"
        names = [f"cortex-m7-{opt}-reviewed" for opt in ("O0", "Os", "O2")]
        names.extend(cpu + "-O2-absent" for cpu in arch_compile.PROFILES)
        for name in names:
            add(name, "compile undefined exports disassembly", status="passed")
    elif kind == "arch-compiler":
        field = "profiles"
        commands.update({cpu + "-cmsis-layout": 0 for cpu in arch_compile.PROFILES})
        for item in arch_compile.software_profiles():
            name, cpu = item["name"], item["facts"]["cpu"]["arch"]
            add(name, "macros atomic-compile atomic-undefined atomic-disassembly "
                "production-atomic-compile production-atomic-assembly production-atomic-undefined "
                "production-atomic-disassembly", cpu=cpu, resolved_profile=item["profile"],
                status="primitive_compile_passed")
            for suffix in ("missing", "invalid", "unknown"):
                commands[f"{name}-dwt-{suffix}-rejection"] = 1
            for dwt in (0, 1):
                if dwt and not arch_compile.profile(cpu).mainline:
                    commands[name + "-dwt1-rejection"] = 1
                    continue
                for unit in ("", "-cycle"):
                    for step in ("compile", "assembly", "undefined", "exports", "disassembly", "attributes"):
                        commands[f"{name}-dwt{dwt}{unit}-{step}"] = 0
    else:
        raise ValueError("unknown target report " + kind)
    return field, positive, negative, commands, refusals


def instances(relative):
    kind = Path(relative).parent.name
    _, positive, negative, commands, _ = _plan(kind)
    rejected = [label for label, code in commands.items() if code] if kind == "arch-compiler" else negative
    return ([f"report/{relative}/positive/{name}" for name in positive] +
            [f"report/{relative}/negative/{name}" for name in rejected])


def _check_target(label, argv):
    if label.endswith(("-build", "-expected-rejection")) or label in (
            "missing-idle-link", "ccm-unselected-link"):
        target = label.removesuffix("-build").removesuffix("-expected-rejection")
        special = {"ccm-authored-budget": "ccm-authored-overflow",
                   "missing-idle-link": "missing-idle-provider", "ccm-unselected-link": "ccm-unselected"}
        if "--build" not in argv:
            raise ValueError("missing target build " + label)
        parts = Path(argv[argv.index("--build") + 1]).parts
        if parts[-1] == "build":
            parts = parts[:-1]
        actual = "-".join(parts[-2:]) if parts[-1] in ("secure", "nonsecure") else parts[-1]
        if actual != special.get(target, target):
            raise ValueError("target build belongs to another variant " + label)
    elif label.endswith("-rejection"):
        if "-c" not in argv or "-o" not in argv or Path(argv[argv.index("-o") + 1]).stem != (
                label.removesuffix("-rejection")):
            raise ValueError("wrong compiler rejection " + label)


def check_commands(rows, expected, directory):
    """Require a unique recorded invocation and actual exit for each intended stage."""
    pending = dict(expected)
    for index, row in enumerate(rows):
        argv = row["argv"]
        label = Path(row["stdout"]["path"]).stem.partition("-")[2]
        if (not isinstance(argv, list) or not argv or not all(isinstance(arg, str) and arg for arg in argv)
                or not row["cwd"] or type(row["returncode"]) is not int or "error" in row
                or row["returncode"] != pending.pop(label, None)):
            raise ValueError("incorrect target command or exit " + label)
        _check_target(label, argv)
        for stream in ("stdout", "stderr"):
            item = row[stream]
            path = Path(item["path"])
            if (path.name != f"{index:03d}-{label}.{stream}" or type(item["bytes"]) is not int
                    or item["bytes"] < 0 or not sha256_value(item["sha256"])):
                raise ValueError("invalid target transcript " + label)
            if directory is not None:
                if path != directory / path.name:
                    raise ValueError("wrong target directory " + label)
                with regular_file(path, nonempty=False).open("rb") as content:
                    if path.stat().st_size != item["bytes"] or stream_digest(content) != item["sha256"]:
                        raise ValueError("wrong target transcript " + label)
        if row["returncode"] and not (row["stdout"]["bytes"] or row["stderr"]["bytes"]):
            raise ValueError("rejection lacks a diagnostic " + label)
    if pending:
        raise ValueError("missing target commands " + str(sorted(pending)[:3]))


def _match(rows, expected, key):
    if not isinstance(rows, list) or sorted(row[key] for row in rows) != sorted(expected):
        raise ValueError("incomplete or duplicated target variants")
    for row in rows:
        for field, value in expected[row[key]].items():
            if type(row[field]) is not type(value) or row[field] != value:
                raise ValueError("wrong target identity: " + field)


def check(kind, report, directory):
    field, positive, negative, commands, refusals = _plan(kind)
    if (report["status"] != "passed" or not positive or
            any(report.get(key, True) is not True for key in ("source_inputs_stable", "tools_stable"))):
        raise ValueError("incomplete target execution " + kind)
    rows = report[field]
    _match(rows, positive, "define" if kind == "stm32f4-devices" else "name")
    if kind == "stm32-memory":
        _match(report["negative_executions"], negative, "kind")
    else:
        for item in negative.values():
            item.update(status="expected_rejection_observed", physical_status="not_executed",
                        qualifies_positive_link=False)
        _match(report.get("expected_rejections", []), negative, "name")
    if kind == "arch-compiler":
        _match(report["cmsis_layout"]["profiles"], dict.fromkeys(arch_compile.PROFILES, {}), "cpu")
        for row in rows:
            status = "compiled" if arch_compile.profile(row["cpu"]).mainline else "rejected_as_required"
            _match(row["dwt_profiles"], {0: dict(status="compiled"), 1: dict(status=status)}, "dwt")
    if kind == "stm32f4-devices":
        for row in rows:
            name = row["define"]
            checks = "dependencies compile startup link symbols elf".split()
            check_commands(row["commands"], dict.fromkeys(checks, 0), directory and directory / name)
            if not any("-D" + name in command["argv"] for command in row["commands"]):
                raise ValueError("wrong device compiler selector " + name)
    check_commands(report["commands"], commands, directory)
    check_commands(report.get("expected_rejection_commands", []), refusals,
                   directory and directory / "expected-rejections")
