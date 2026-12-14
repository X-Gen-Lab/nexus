"""Build and inspect the limited Windows ESP-IDF consumer. Never flash it."""
from __future__ import annotations

import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import shutil
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from tools.dev import process
from tools.evidence.common import (
    atomic_json, digest, file_identity, git_observation_environment, load_json,
    run_adapter, stream_digest,
)

PROJECT = ROOT / "tests/integration/esp32c3"
MAIN = PROJECT / "main/main.c"
CRC = ROOT / "components/algorithms/src/crc.c"
LOCK_PATH = ROOT / "dependencies/esp-idf.lock.json"
LOCK = dict(load_json(LOCK_PATH), target="esp32c3")
APP = "nexus_c3_probe"
DRIVER = "riscv32-esp-elf"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def kernel_tick(config, expected):
    require(config["IDF_TARGET"] == LOCK["target"] and config["IDF_TARGET_ARCH"] == "riscv"
            and config["FREERTOS_UNICORE"] is True, "unexpected IDF target or kernel")
    tick = config["FREERTOS_HZ"]
    require(type(tick) is int and tick > 0 and (expected is None or tick == expected),
            "FreeRTOS tick conflict")
    return tick


def check_elf(header, *, executable):
    """Require ELF32 little-endian RISC-V, compressed instructions, soft-float ILP32."""
    require(len(header) >= 52 and header[:7] == b"\x7fELF\x01\x01\x01"
            and int.from_bytes(header[16:18], "little") == (2 if executable else 1)
            and int.from_bytes(header[18:20], "little") == 243
            and int.from_bytes(header[36:40], "little") == 1, "wrong RISC-V ELF or ABI")


def check_sources(sources, sdk, build, boot):
    """The two application translation units cannot add a second platform."""
    generated = {build / "project_elf_src_esp32c3.c"}
    if not boot:
        generated.update({MAIN, CRC, build / "x509_crt_bundle.S"})
    vendor = sdk / "components"
    require(len(sources) == len(set(sources)) and
            all(path in generated or path.is_relative_to(vendor) for path in sources),
            "duplicate or foreign source")
    if boot:
        require(vendor / "bootloader/subproject/main/bootloader_start.c" in sources,
                "missing IDF bootloader")
    else:
        require({MAIN, CRC, vendor / "esp_system/port/cpu_start.c",
                 vendor / "freertos/FreeRTOS-Kernel/tasks.c"} <= set(sources),
                "missing IDF owner or consumer")


def check_symbols(lines, elf, expected):
    """Check both final symbols and their unique providers among linked archives."""
    owners = {symbol: Counter() for symbol in expected}
    for line in lines:
        fields = line.split()
        if len(fields) == 3 and fields[-1] in owners:
            owners[fields[-1]][fields[0].split(":")[0]] += 1
    for symbol, name in expected.items():
        archive = f"esp-idf/{name}/lib{name}.a"
        require(owners[symbol] == {elf: 1, archive: 1}, "wrong owner for " + symbol)


def sdk_source(sdk, env):
    """Reject uninitialized checkouts before IDF can run submodule update."""
    def git(*args):
        return run_adapter(["git", *args], 90, cwd=sdk, env=env).decode().strip()

    require(git("rev-parse", "HEAD") == LOCK["commit"] ==
            git("rev-list", "-1", "refs/tags/" + LOCK["tag"]), "ESP-IDF revision mismatch")
    git("diff", "--quiet", "--ignore-submodules=all", "HEAD")
    status = run_adapter(["git", "submodule", "status"], 90, cwd=sdk, env=env).decode()
    require(status and all(row.startswith(" ") for row in status.splitlines()),
            "initialize exact SDK submodules before probing")
    return {row.split()[1]: row.split()[0] for row in status.splitlines()}


def toolchain(sdk, archive, compiler):
    """Use the release's own tools.json and compare installed tools to the ZIP."""
    tools = load_json(sdk / "tools/tools.json")["tools"]
    tool, = (t for t in tools if t["name"] == DRIVER)
    version, = (v for v in tool["versions"] if v["status"] == "recommended")
    package = version["win64"]
    identity = file_identity(archive)
    require(identity["sha256"] == package["sha256"] and identity["size"] == package["size"],
            "RISC-V toolchain archive mismatch")
    root = compiler.parent.parent
    installed = {}
    with zipfile.ZipFile(archive) as z:
        def verify(name, path):
            installed[name] = file_identity(path)
            with z.open(DRIVER + "/" + path.relative_to(root).as_posix()) as member:
                require(stream_digest(member) == installed[name]["sha256"],
                        "installed tool differs from archive: " + name)

        for name in ("gcc", "g++", "nm", "readelf", "ar"):
            verify(name, root / "bin" / f"{DRIVER}-{name}.exe")
        for name in ("cc1", "cc1plus", "as", "ld", "collect2"):
            executable = run_adapter([str(compiler), "-print-prog-name=" + name], 30)
            verify(name, Path(executable.decode().strip()).resolve(strict=True))
    return {"version": version["name"], "package": package, "installed": installed}


def consumer_inputs(build, objects):
    """Use actual dependencies for both sides of the C ABI."""
    deps = run_adapter(["ninja", "-t", "deps", *objects], 30, cwd=build).decode()
    require(len(objects) == deps.count("(VALID)") == 2, "missing Ninja dependency records")
    files = {Path(line.strip()).resolve() for line in deps.splitlines() if line.startswith("    ")}
    local = {p for p in files if p.is_relative_to(ROOT) and not p.is_relative_to(build)}
    require({CRC, MAIN} <= local and all(p in (CRC, MAIN) or
            p.is_relative_to(ROOT / "components/algorithms/include") or
            p.is_relative_to(ROOT / "core/include") for p in local), "unexpected Nexus dependency")
    return [file_identity(p) for p in sorted(files)]


def inspect_image(build, sdk, compiler, boot):
    project = load_json(build / "project_description.json")
    name = "bootloader" if boot else APP
    elf = name + ".elf"
    require(project["target"] == LOCK["target"] and project["git_revision"] == LOCK["tag"]
            and Path(project["idf_path"]) == sdk and Path(project["build_dir"]) == build
            and Path(project["c_compiler"]) == compiler and project["app_elf"] == elf
            and project["app_bin"] == name + ".bin", "IDF build identity mismatch")
    external = {} if boot else {"main": MAIN.parent, "nexus_crc": PROJECT / "components/nexus_crc"}
    info = project["build_component_info"]
    require(external.keys() <= info.keys() and "freertos" in info, "missing component")
    for key, part in info.items():
        directory = Path(part["dir"]).resolve()
        if key in external:
            require(directory == external[key], "foreign application component")
        else:
            require(directory.is_relative_to(sdk / "components"), "foreign IDF component")
    rows = json.loads((build / "compile_commands.json").read_bytes())
    sources = [Path(row["file"]).resolve() for row in rows]
    check_sources(sources, sdk, build, boot)
    require(len(set(row["output"] for row in rows)) == len(rows), "shared object path")
    drivers = {compiler, compiler.with_name(DRIVER + "-g++.exe")}
    inspect = [elf]
    for row, source in zip(rows, sources, strict=True):
        command = row["command"]
        obj = (build / row["output"]).resolve()
        require(Path(row["directory"]) == build and obj.is_relative_to(build)
                and any(command.startswith((str(d) + " ", f'"{d}" ')) for d in drivers)
                and "-fshort-enums" not in command, "foreign compiler or ABI")
        with obj.open("rb") as stream:
            check_elf(stream.read(52), executable=False)
        if source in (MAIN, CRC):
            inspect.append(row["output"])
    check_elf((build / elf).read_bytes(), executable=True)
    attributes = run_adapter([str(compiler.with_name(DRIVER + "-readelf.exe")), "-A", *inspect],
                             30, cwd=build).decode()
    arch = re.findall(r'Tag_RISCV_arch: "([^"]+)"', attributes)
    require(len(arch) == len(inspect) and len(set(arch)) == 1 and arch[0].startswith("rv32i"),
            "inconsistent RISC-V object attributes")
    mapping = (build / (name + ".map")).read_text(encoding="utf-8").replace("\\", "/")
    # GNU ld can rescan one archive several times. Count distinct archives.
    loads = set(re.findall(r"^LOAD (.+)$", mapping, re.MULTILINE))
    libraries = sorted(p for p in loads if p.startswith("esp-idf/") and p.endswith(".a"))
    generated = f"CMakeFiles/{elf}.dir/project_elf_src_esp32c3.c.obj"
    for entry in loads - set(libraries) - {generated}:
        require(Path(entry).resolve().is_relative_to(compiler.parent.parent),
                "foreign link input")
    expected = {"call_start_cpu0": "main"} if boot else {
        "call_start_cpu0": "esp_system", "vTaskStartScheduler": "freertos",
        "app_main": "main", "esp_timer_get_time": "esp_timer",
        "nx_crc32_iso_hdlc": "nexus_crc", "nx_crc_update": "nexus_crc",
        "nx_crc_finish": "nexus_crc",
    }
    symbols = run_adapter([str(compiler.with_name(DRIVER + "-nm.exe")), "-A", "-g",
                           "--defined-only", elf, *libraries], 60, cwd=build).decode()
    check_symbols(symbols.splitlines(), elf, expected)
    paths = [elf, name + ".map", name + ".bin", "project_description.json",
             "compile_commands.json", ".ninja_log", *inspect[1:], *libraries]
    result = {"objects": len(rows), "architecture": arch[0], "owners": expected,
              "artifacts": [file_identity(build / p) for p in paths]}
    if not boot:
        result["consumer_inputs"] = consumer_inputs(build, inspect[1:])
    return result, sources


def inspect_outputs(build, python, expected):
    config = load_json(build / "config/sdkconfig.json")
    tick = kernel_tick(config, expected)
    flash = load_json(build / "flasher_args.json")
    layout = {flash[k]["offset"]: flash[k]["file"] for k in ("app", "bootloader", "partition-table")}
    require(flash["extra_esptool_args"]["chip"] == LOCK["target"] and layout == flash["flash_files"]
            and set(layout.values()) == {APP + ".bin", "bootloader/bootloader.bin",
                                         "partition_table/partition-table.bin"}, "IDF partition layout")
    for name in (APP, "bootloader/bootloader"):
        # image-info only decodes a local file. No serial port is opened.
        report = run_adapter([str(python), "-B", "-m", "esptool", "--chip", LOCK["target"],
                              "image-info", name + ".bin"], 60, cwd=build).decode()
        require("Chip ID: 5 (ESP32-C3)" in report
                and re.search(r"Checksum: 0x[\da-f]+ \(valid\)", report)
                and re.search(r"Validation hash: [\da-f]{64} \(valid\)", report),
                "invalid ESP32-C3 binary")
        if name == APP:
            require("ELF file SHA256: " + digest(build / (name + ".elf")) in report,
                    "application ELF does not match its image")
    return {"freertos_hz": tick, "flash_files": layout, "inputs": [
        file_identity(build / p) for p in ("sdkconfig", "config/sdkconfig.json",
                                           "flasher_args.json", flash["partition-table"]["file"])]}


def probe(output, archive, expected):
    sdk = Path(os.environ["IDF_PATH"]).resolve(strict=True)
    output = output.resolve()
    require(not output.is_relative_to(sdk) and not output.is_relative_to(PROJECT),
            "build outside the SDK and fixture")
    output.mkdir(parents=True, exist_ok=False)
    env = git_observation_environment()
    env.update(IDF_COMPONENT_MANAGER="0", IDF_TARGET=LOCK["target"], PYTHONDONTWRITEBYTECODE="1",
               GIT_ALLOW_PROTOCOL="file", GIT_NO_LAZY_FETCH="1", GIT_TERMINAL_PROMPT="0",
               TMP=str(output), TEMP=str(output), TMPDIR=str(output))
    submodules = sdk_source(sdk, env)
    python = Path(env["IDF_PYTHON_ENV_PATH"]) / "Scripts/python.exe"
    driver = shutil.which(DRIVER + "-gcc")
    require(driver and python.is_file(), "missing ESP-IDF compiler or Python")
    compiler = Path(driver).resolve()
    tools = toolchain(sdk, archive, compiler)
    inputs = [Path(__file__), LOCK_PATH, sdk / "tools/tools.json",
              PROJECT / "CMakeLists.txt", MAIN.parent / "CMakeLists.txt",
              PROJECT / "components/nexus_crc/CMakeLists.txt", CRC, MAIN, python,
              Path(shutil.which("cmake") or ""), Path(shutil.which("ninja") or "")]
    before = [file_identity(p) for p in inputs]
    build = output / "b"
    configure = ["cmake", "-S", str(PROJECT), "-B", str(build), "-G", "Ninja",
                 "-DIDF_TARGET=" + LOCK["target"], "-DPYTHON=" + python.as_posix(),
                 "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"]
    if expected is not None:
        configure.append("-DNEXUS_EXPECT_FREERTOS_HZ=" + str(expected))
    receipts = []
    for stage, command in (("configure", configure), ("build", ["cmake", "--build", str(build)])):
        log = output / (stage + ".log")
        result = process.run(command, cwd=output, env=env, log=log, stage=stage)
        require(result.returncode == 0, "ESP-IDF " + stage + " failed, see " + str(log))
        receipts.append(file_identity(result.receipt_path))
    app, sources = inspect_image(build, sdk, compiler, False)
    boot, boot_sources = inspect_image(build / "bootloader", sdk, compiler, True)
    outputs = inspect_outputs(build, python, expected)
    require(app["architecture"] == boot["architecture"], "app/bootloader ABI mismatch")
    require(sdk_source(sdk, env) == submodules, "SDK changed during build")
    require(before == [file_identity(p) for p in inputs], "probe input changed during build")
    require(all(file_identity(v["path"]) == v for v in tools["installed"].values()),
            "toolchain changed during build")
    used = {}
    for path, commit in submodules.items():
        if any(s.is_relative_to(sdk / path) for s in sources + boot_sources):
            run_adapter(["git", "diff", "--quiet", "HEAD"], 60, cwd=sdk / path, env=env)
            used[path] = commit
    report = {"schema_version": 1, "kind": "esp32c3_component_probe", "qualification": False,
              "physical_status": "not_executed", "backend": "esp-idf", "sdk": LOCK,
              "compiled_gitlinks": used, "toolchain": tools, "commands": receipts, "inputs": before,
              "application": app, "bootloader": boot, "configuration": outputs}
    atomic_json(output / "probe.json", report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, required=True, help="IDF Win64 RISC-V compiler ZIP")
    parser.add_argument("--output", type=Path, required=True, help="fresh build and evidence directory")
    parser.add_argument("--expect-freertos-hz", type=int, help="check the vendor value without setting it")
    args = parser.parse_args()
    try:
        probe(args.output, args.archive, args.expect_freertos_hz)
    except (OSError, KeyError, ValueError, zipfile.BadZipFile) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
