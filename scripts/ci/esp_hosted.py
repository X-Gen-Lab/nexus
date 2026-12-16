"""Inspect an offline ESP-IDF hosted build. Never access a device."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts.ci.esp32c3_probe import check_elf, check_symbols, require
from tools.esp_idf.identity import verify
from tools.evidence.common import atomic_json, digest, load_json, regular_file
from tools.evidence.identity import observe_git_source

CHIPS = {"esp32": 0, "esp32c3": 5, "esp32s3": 9, "esp32c6": 13}


ARTIFACTS = ("hosted_check.elf", "hosted_check.bin", "hosted_check.map",
             "bootloader/bootloader.bin", "bootloader/bootloader.elf",
             "partition_table/partition-table.bin", "compile_commands.json",
             "esp-idf/nexus/bindings/resolved.json", "config/sdkconfig.json")


def expected_owners(boot, psram=False):
    if psram and not boot:
        return {**expected_owners(False), "__atomic_compare_exchange_4": "esp_libc",
                "__atomic_s32c1i_compare_exchange_4": "esp_libc",
                "nx_arch_atomic_storage": "nexus"}
    return {"call_start_cpu0": "main"} if boot else {
        "call_start_cpu0": "esp_system", "vTaskStartScheduler": "freertos",
        "esp_timer_get_time": "esp_timer", "app_main": "main",
        "nx_idf_attach": "nexus", "nx_idf_detach": "nexus",
        "nx_os_now_us": "nexus", "nx_arch_critical_enter": "nexus"}


def atomic_providers(undefined, linked, workaround):
    """Resolve only retained IDF RMW helpers. Publication stays inline."""
    helpers = set(re.findall(r"\bU\s+(__atomic_\w+)", undefined))
    allowed = {"__atomic_compare_exchange_4", "__atomic_fetch_add_4", "__atomic_fetch_sub_4"}
    require(helpers <= allowed and bool(helpers) == workaround, "unexpected atomic dispatch")
    retained = {line.split()[-1] for line in linked.splitlines()
                if line.startswith("hosted_check.elf:") and len(line.split()) == 3}
    return {symbol: "esp_libc" for symbol in sorted(helpers & retained)}


def check_driver(target, name):
    prefix = "riscv32-esp" if target in ("esp32c3", "esp32c6") else "xtensa-" + target
    require(name in (prefix + "-elf-gcc", prefix + "-elf-g++"),
            "wrong compiler for target")


def check_abi(header, target, executable, command):
    require("-fshort-enums" not in command, "short enum ABI")
    if target in ("esp32c3", "esp32c6"):
        check_elf(header, executable=executable)
    else:
        require(len(header) >= 52 and header[:7] == b"\x7fELF\x01\x01\x01"
                and int.from_bytes(header[16:18], "little") == (2 if executable else 1)
                and int.from_bytes(header[18:20], "little") == 94, "wrong Xtensa ABI")


def check_image(image, elf, target, boot=False):
    require(len(image) > 208 and image[0] == 0xe9 and 0 < image[1] <= 16
            and image[4:8] == elf[24:28] and image[23] == 1
            and int.from_bytes(image[12:14], "little") == CHIPS[target]
            and hashlib.sha256(image[:-32]).digest() == image[-32:], "bad image")
    if not boot:
        require(image[176:208] == hashlib.sha256(elf).digest(), "wrong application ELF")
    offset, checksum = 24, 239
    for _ in range(image[1]):
        size = int.from_bytes(image[offset + 4:offset + 8], "little")
        offset += 8
        require(size % 4 == 0 and offset + size <= len(image) - 33, "segment bounds")
        for byte in image[offset:offset + size]:
            checksum ^= byte
        offset += size
    require(len(image) == offset // 16 * 16 + 48 and checksum == image[-33],
            "segment checksum mismatch")


def layout(elf):
    from elftools.elf.elffile import ELFFile
    with elf.open("rb") as stream:
        obj = ELFFile(stream)
        return {s.name: s.data_size for s in obj.iter_sections()
                if s["sh_flags"] & 2 and s.data_size}


def run(build, *args):
    return subprocess.check_output(args, cwd=build, text=True, timeout=120)


def source_evidence(sources, root, build, target):
    """IDF v6 project.cmake creates one empty CMake executable input per build."""
    marker = build / f"project_elf_src_{target}.c"
    result = {}
    for source in sources:
        if source == marker:
            content = regular_file(source, nonempty=False).read_bytes()
            require(content == b"", "modified IDF executable placeholder")
            result[str(source)] = hashlib.sha256(content).hexdigest()
        elif source.is_relative_to(root):
            result[str(source)] = digest(source)
    return result


def check_providers(root, sources, bindings, *,
                    extensions=("adc", "counter", "partition", "twai", "wave", "socket")):
    """The hosted_check ABI fixture requires every extension even when relocated."""
    directory = root / "soc/espressif"
    expected = {row["kind"] + ".c" for row in bindings}
    actual = {path.name for path in sources if path.parent == directory}
    require(actual == expected, f"wrong hosted provider set: {sorted(actual ^ expected)}")
    require(root / "io/src/mechanisms/wake.c" not in sources,
            "hosted providers do not use the NVIC wake policy")
    socket = root / "integrations/esp_idf/nexus/socket.c"
    advanced = directory / "advanced"
    selected = {socket if name == "socket" else advanced / f"{name}.c" for name in extensions}
    direct = {path for path in sources if path == socket or path.parent == advanced}
    require(direct == selected, f"wrong hosted extension set: {sorted(direct ^ selected)}")


def inspect(build, sdk, root, target, boot):
    name = "bootloader" if boot else "hosted_check"
    elf = build / (name + ".elf")
    binary = build / (name + ".bin")
    check_abi(elf.read_bytes()[:52], target, True, "")
    check_image(binary.read_bytes(), elf.read_bytes(), target, boot)
    rows = json.loads((build / "compile_commands.json").read_bytes())
    project = Path(load_json(build / "project_description.json")["project_path"])
    outputs, sources, drivers = set(), set(), set()
    inspected = []
    for row in rows:
        obj = (build / row["output"]).resolve()
        source = Path(row["file"]).resolve()
        require(obj.is_relative_to(build) and obj not in outputs and source not in sources,
                f"duplicate or foreign object: {source}")
        require(source.stat().st_mtime_ns <= obj.stat().st_mtime_ns <= elf.stat().st_mtime_ns,
                f"stale source, object or executable: {source}")
        sources.add(source)
        outputs.add(obj)
        require(source.is_relative_to(sdk / "components") or source.is_relative_to(build)
                or (not boot and (source.is_relative_to(root) or source == project / "main/main.c")),
                f"foreign source: {source}")
        if source.is_relative_to(root):
            require(not source.relative_to(root).as_posix().startswith(
                ("ext/", "vendors/", "soc/stm32/", "soc/gd32/")), "wrong platform")
        compiler = Path(shlex.split(row["command"])[0])
        check_driver(target, compiler.name)
        drivers.add(compiler.parent)
        with obj.open("rb") as stream:
            check_abi(stream.read(52), target, False, row["command"])
        if "__idf_nexus.dir" in row["output"] or source == project / "main/main.c":
            inspected.append(obj)
    require(len(drivers) == 1, "multiple toolchains")
    driver = Path(next(shlex.split(row["command"])[0] for row in rows
                       if row["file"].endswith(".c")))
    verify(sdk, driver, archives=not boot)
    prefix = driver.name.removesuffix("gcc")
    nm = driver.with_name(prefix + "nm")
    mapping = (build / (name + ".map")).read_text()
    archives = sorted(set(re.findall(r"^LOAD (esp-idf/.*?\.a)$", mapping, re.M)))
    expected = expected_owners(boot)
    symbols = run(build, nm, "-A", "-g", "--defined-only", elf.name, *archives)
    if not boot:
        plan = load_json(build / "esp-idf/nexus/bindings/resolved.json")
        check_providers(root, sources, plan["bindings"])
        workaround = load_json(build / "config/sdkconfig.json").get(
            "STDATOMIC_S32C1I_SPIRAM_WORKAROUND", False)
        require(not workaround or target == "esp32s3", "unexpected atomic workaround")
        undefined = run(build, nm, "-u", "esp-idf/nexus/libnexus.a")
        expected = expected_owners(False, workaround)
        require(atomic_providers(undefined, symbols, workaround) ==
                ({"__atomic_compare_exchange_4": "esp_libc"} if workaround else {}),
                "unexpected retained RMW helper")
    check_symbols(symbols.splitlines(), elf.name, expected)
    if not boot:
        for path in ("freertos/FreeRTOS-Kernel/tasks.c", "esp_system/port/cpu_start.c"):
            require(sdk / "components" / path in sources, "missing SDK owner")
        require(len([s for s in sources if s.name == "tasks.c"]) == 1, "duplicate kernel")
        attributes = run(build, driver.with_name(prefix + "readelf"), "-A", *inspected)
        if target in ("esp32c3", "esp32c6"):
            isa = re.findall(r'Tag_RISCV_arch: "([^"]+)"', attributes)
            require(len(isa) == len(inspected) and len(set(isa)) == 1, "mixed ISA")
        deps = run(build, "ninja", "-t", "deps", *[o.relative_to(build) for o in inspected])
        require("(STALE)" not in deps and "deps not found" not in deps, "stale dependencies")
        headers = {Path(line.strip()).resolve() for line in deps.splitlines()
                   if line.startswith("    ") and line.strip().endswith(".h")}
        require(root / "core/include/nexus/core/status.h" in headers and
                all(h.is_relative_to(root) or h.is_relative_to(build) or h.is_relative_to(sdk)
                    or h.is_relative_to(driver.parent.parent) or h.is_relative_to(project)
                    for h in headers), "foreign include")
        request, = [o for o in inspected if o.name == "request.c.obj"]
        require("__atomic_" not in run(build, nm, "-u", request), "atomic helper")
    return {"compiler": digest(driver), "units": len(rows), "owners": expected,
            "sources": source_evidence(sources, root, build, target),
            "headers": {str(h): digest(h) for h in headers if h.is_relative_to(root)}
            if not boot else {}}


def check_partition(build, sdk, table, config):
    settings = load_json(config)
    flashing = load_json(build / "flasher_args.json")
    partition = flashing["partition-table"]
    app = flashing["app"]
    offset = settings["PARTITION_TABLE_OFFSET"]
    require(int(partition["offset"], 0) == offset and partition["file"] == str(table.relative_to(build))
            and flashing["flash_files"][app["offset"]] == app["file"] == "hosted_check.bin",
            "wrong flash inputs")
    tools = sdk / "components/partition_table"
    run(build, sys.executable, tools / "check_sizes.py", "--offset", hex(offset),
        "partition", "--type", "app", table, app["file"])
    # The qualification fixture uses the upstream single-factory layout.
    require(settings["PARTITION_TABLE_SINGLE_APP"], "unexpected partition layout")
    with tempfile.TemporaryDirectory() as directory:
        expected = Path(directory) / "partition.bin"
        run(build, sys.executable, tools / "gen_esp32part.py", "--offset", hex(offset),
            tools / "partitions_singleapp.csv", expected)
        require(table.read_bytes() == expected.read_bytes(), "modified partition table")
    raw = table.read_bytes()
    require(any(raw[pos:pos+3] == b"\xaa\x50\x00"
                and int.from_bytes(raw[pos+4:pos+8], "little") == int(app["offset"], 0)
                for pos in range(0, len(raw), 32)), "wrong application offset")


def report(build, root, target, assembly):
    sdk = Path(os.environ["IDF_PATH"]).resolve()
    generated = build / "esp-idf/nexus/bindings"
    config = build / "config/sdkconfig.json"
    with tempfile.TemporaryDirectory() as directory:
        fresh = Path(directory) / "bindings"
        run(build, sys.executable, "-B", root / "tools/esp_idf/generate.py",
            "--target", target, "--config", assembly, "--sdkconfig", config, "--output", fresh)
        for path in fresh.iterdir():
            require(path.read_bytes() == (generated / path.name).read_bytes(), "stale generated binding")
    description = load_json(build / "project_description.json")
    require(description["target"] == target and Path(description["build_dir"]) == build
            and Path(description["idf_path"]) == sdk, "target or build path mismatch")
    manifest = root / ".nexus-source-sdk.json"
    if manifest.exists():
        from tools.configure.sdk import verify_sdk_package
        identity = verify_sdk_package(root)
        provenance = {"commit": identity["source_revision"], "tree": identity["source_tree"],
                      "dirty": not identity["publishable"], "manifest_sha256": digest(manifest)}
    else:
        provenance = observe_git_source(root)
    if not provenance["dirty"] and not manifest.exists() and not load_json(config)["APP_REPRODUCIBLE_BUILD"]:
        require(description["project_version"] == run(root, "git", "describe", "--always",
                "--tags", "--dirty").strip(), "wrong checkout revision")
    app = inspect(build, sdk, root, target, False)
    boot = inspect(build / "bootloader", sdk, root, target, True)
    table = build / "partition_table/partition-table.bin"
    check_partition(build, sdk, table, config)
    artifacts = {name: {"sha256": digest(build / name), "bytes": (build / name).stat().st_size}
                 for name in ARTIFACTS}
    return dict(target=target, status="passed", source=provenance["commit"],
                source_tree=provenance["tree"], dirty=provenance["dirty"], provenance=provenance,
                artifacts=artifacts,
                sdk_commit=run(sdk, "git", "rev-parse", "HEAD").strip(), app=app, boot=boot,
                memory=layout(build / "hosted_check.elf"), physical_qualification="not_executed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("build", "root", "output", "assembly"):
        parser.add_argument("--" + flag, required=True, type=Path)
    parser.add_argument("--target", required=True, choices=CHIPS)
    parser.add_argument("--budget", action="store_true",
                        help="enforce the hosted fixture budget and bind memory.json")
    parser.add_argument("--tool-report", type=Path, help="bind the shared ESP-IDF unittest receipt")
    args = parser.parse_args()
    build = args.build.resolve()
    assembly = args.assembly.resolve()
    result = report(build, args.root.resolve(), args.target, assembly)
    if args.budget:
        from scripts.ci.esp_budget import hosted_budget
        memory = build / "memory.json"
        atomic_json(memory, hosted_budget(args.root.resolve(), assembly, build / "hosted_check.elf"))
        result["budget_sha256"] = digest(memory)
    if args.tool_report:
        result["tool_report_sha256"] = digest(args.tool_report)
    atomic_json(args.output, result)
