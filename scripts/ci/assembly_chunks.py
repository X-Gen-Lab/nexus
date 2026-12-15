"""Run independent ARM, provider and feature contracts in shared CI workers."""

import argparse
from dataclasses import asdict, dataclass
from functools import cache
import hashlib
import json
import os
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from scripts.ci import scheduling
from scripts.ci.reference_matrix import reference_matrix
from tools.dev import dependencies, process
from tools.dev.presets import Presets
from tools.evidence.common import atomic_json

# The reviewed provider projects. Each case consumes its authored TOMLs.
PROVIDER_CASES = (
    "can_assembly", "declared_io_assembly", "ethernet_assembly",
    "multi_controller_assembly", "rs485_assembly", "stm32_assembly",
    "stm32f1_adc", "stm32f1_advanced_pwm", "stm32f1_buses", "stm32f1_can",
    "stm32f1_can_connectivity", "stm32f1_can_normal", "stm32f1_connectivity_dwc",
    "stm32f1_connectivity_host", "stm32f1_dac", "stm32f1_encoder",
    "stm32f1_eth_mii", "stm32f1_exti", "stm32f1_family", "stm32f1_flash",
    "stm32f1_flash_observe", "stm32f1_fsmc", "stm32f1_i2c_10bit",
    "stm32f1_i2c_master_irq", "stm32f1_i2c_target", "stm32f1_i2s2",
    "stm32f1_lwip_ipv4", "stm32f1_mdio", "stm32f1_pma_device", "stm32f1_pvd",
    "stm32f1_pwm", "stm32f1_pwm_adc", "stm32f1_rtc", "stm32f1_sdio",
    "stm32f1_spi_dma", "stm32f1_spi_dual", "stm32f1_stop", "stm32f1_timer_capture",
    "stm32f1_timer_pulse", "stm32f1_uart9n1", "stm32f1_uart_flow",
    "stm32f1_uart_half_duplex", "stm32f1_uart_irda", "stm32f1_uart_lin",
    "stm32f1_uart_ports", "stm32f1_uart_remap", "stm32f1_uart_rx_dma",
    "stm32f1_uart_smartcard", "stm32f1_uart_sync", "stm32f1_vldiscovery",
    "stm32f1_watchdog", "stm32f1_window_watchdog", "stm32f1_wwdg_early_warning",
    "stm32f4_family", "stm32f4_gpio", "timer_assembly", "usb_assembly",
)

# Larger link step from runs 48970540372 and 48976533115. Placement only.
PROVIDER_SECONDS = {
    "can_assembly": 28,
    "declared_io_assembly": 95,
    "ethernet_assembly": 26,
    "multi_controller_assembly": 350,
    "rs485_assembly": 13,
    "stm32_assembly": 194,
    "stm32f1_adc": 70,
    "stm32f1_advanced_pwm": 14,
    "stm32f1_buses": 21,
    "stm32f1_can": 20,
    "stm32f1_can_connectivity": 18,
    "stm32f1_can_normal": 21,
    "stm32f1_connectivity_dwc": 90,
    "stm32f1_connectivity_host": 44,
    "stm32f1_dac": 46,
    "stm32f1_encoder": 23,
    "stm32f1_eth_mii": 43,
    "stm32f1_exti": 13,
    "stm32f1_family": 128,
    "stm32f1_flash": 72,
    "stm32f1_flash_observe": 15,
    "stm32f1_fsmc": 26,
    "stm32f1_i2c_10bit": 21,
    "stm32f1_i2c_master_irq": 23,
    "stm32f1_i2c_target": 22,
    "stm32f1_i2s2": 37,
    "stm32f1_lwip_ipv4": 23,
    "stm32f1_mdio": 17,
    "stm32f1_pma_device": 64,
    "stm32f1_pvd": 14,
    "stm32f1_pwm": 24,
    "stm32f1_pwm_adc": 21,
    "stm32f1_rtc": 18,
    "stm32f1_sdio": 71,
    "stm32f1_spi_dma": 14,
    "stm32f1_spi_dual": 19,
    "stm32f1_stop": 11,
    "stm32f1_timer_capture": 13,
    "stm32f1_timer_pulse": 21,
    "stm32f1_uart9n1": 10,
    "stm32f1_uart_flow": 10,
    "stm32f1_uart_half_duplex": 10,
    "stm32f1_uart_irda": 13,
    "stm32f1_uart_lin": 8,
    "stm32f1_uart_ports": 67,
    "stm32f1_uart_remap": 11,
    "stm32f1_uart_rx_dma": 39,
    "stm32f1_uart_smartcard": 11,
    "stm32f1_uart_sync": 12,
    "stm32f1_vldiscovery": 9,
    "stm32f1_watchdog": 14,
    "stm32f1_window_watchdog": 14,
    "stm32f1_wwdg_early_warning": 10,
    "stm32f4_family": 75,
    "stm32f4_gpio": 26,
    "timer_assembly": 40,
    "usb_assembly": 64,
}
TARGETS = (
    "nexus_firmware", "nexus_bus_owner", "nexus_spi_owner", "nexus_uart_owner",
    "nexus_bmp280", "nexus_bmp280_spi", "nexus_log", "nexus_storage",
    "nexus_flash_storage", "nexus_modbus",
)


@dataclass(frozen=True)
class Case:
    name: str
    preset: str
    directory: str
    commands: list
    required: tuple


def provider(root, name):
    family = name in {"stm32f4_family", "stm32f4_gpio"}
    base = Path("tests/integration/assemblies")
    folder = base / ("stm32f4_family" if family else name)
    files = sorted((root / folder).glob("*.toml"))
    output = "build/controller-routes/" + name
    args = ["scripts/ci/provider_assemblies.py", "--root", ".",
            "--compiler", "arm-none-eabi-gcc", "--output", output,
            "--parallel", "4"]
    if family:
        gpio = name == "stm32f4_gpio"
        files = [p for p in files if p.name.endswith("-gpio.toml") == gpio]
        project = folder / "gpio" if gpio else folder
        args.extend(("--project", project.as_posix()))
    if not files:
        raise ValueError("empty provider fixture: " + name)
    for path in files:
        args.extend(("--fixture", path.relative_to(root).as_posix()))
    return Case(name, "", output, [args], ("report.json",))


def preset_case(name, directory, reference=None, *, targets=(), native=False):
    if not re.fullmatch(r"[A-Za-z0-9_-]+", name):
        raise ValueError("invalid preset name")
    if (not directory.startswith("build/") or ".." in Path(directory).parts or
            re.search(r"[^A-Za-z0-9_./-]", directory)):
        raise ValueError("invalid assembly build directory")
    dev = "tools/dev/dev.py"
    commands = [[dev, "configure", "--preset", name],
                [dev, "build", "--preset", name, "--parallel", "4"]]
    required = ["generated/resolved.json", "compile_commands.json"]
    if reference is not None:
        commands[1].extend(("--target", *TARGETS))
        commands.append([
            "tools/measurement/resources.py",
            "--elf", directory + "/bin/nexus_firmware.elf",
            "--resolved", directory + "/generated/resolved.json",
            "--budget", directory + "/generated/resource-budget.json",
            "--report", directory + "/resource-report.json"])
        required.extend(("bin/nexus_firmware.elf", "bin/nexus_firmware.map",
                         "bin/nexus_firmware.bin", "resource-report.json"))
        if reference["fixture"]:
            commands.append([
                "-B", "tools/hil/prepare.py", "--fixture", reference["fixture"],
                "--resolved", directory + "/generated/resolved.json",
                "--report", directory + "/hil-preparation.json"])
            required.append("hil-preparation.json")
    else:
        if not targets or not all(re.fullmatch(r"[a-zA-Z0-9_-]+", target)
                                  for target in targets):
            raise ValueError("expected explicit feature targets")
        if native:
            required.extend("bin/" + target for target in targets)
        else:
            for target in targets:
                required.extend((f"bin/{target}.elf", f"bin/{target}.resources.json"))
            required.append("bin/provider-retention.json")
    return Case(name, name, directory, commands, tuple(required))


def select(root):
    """Resolve every required command, output and dependency before scheduling."""
    selected = [("provider", (), provider(root, name)) for name in PROVIDER_CASES]
    # Keep one preset snapshot per plan. Never cache a previous worker's inputs.
    presets = Presets(root)

    @cache
    def sources(scope, family, backend, components):
        return dependencies.required_submodules(
            scope, family, backend, root=root, components=components)

    def collect(kind, name, directory, reference=None, targets=()):
        row = dependencies.preset_selection(root, name, presets=presets)
        modules = sources(row["scope"], row["family"], row["backend"],
                          tuple(row["components"]))
        case = preset_case(name, directory, reference, targets=targets,
                           native=row["scope"] == "native")
        selected.append((kind, modules, case))

    for row in reference_matrix(root, presets=presets)["include"]:
        collect("arm", row["preset"], row["build_dir"], row)
    for name, (entry, origin) in presets.rows["configure"].items():
        if (origin == root / "cmake/presets/verification.json" and
                name.startswith("fixture-io-evolution-") and not entry.get("hidden")):
            configure = presets.selected("configure", name)
            directory = Path(configure["binaryDir"]).relative_to(root).as_posix()
            build = presets.selected("build", name)
            if build["configurePreset"] != name:
                raise ValueError("feature uses a different configure preset")
            collect("feature", name, directory, targets=build["targets"])
    if {kind for kind, _, _ in selected} != {"provider", "arm", "feature"}:
        raise ValueError("empty assembly scope")
    validate([case for _, _, case in selected])
    return tuple(selected)


def provider_seconds(name):
    seconds = PROVIDER_SECONDS.get(name)
    return seconds if type(seconds) is int and seconds > 0 else 21  # historical median


def schedule(selection, *, provider_shards=7):
    """Balance providers and keep fixtures with identical source requirements together."""
    validate([case for _, _, case in selection])
    providers = {case.name: case for kind, _, case in selection if kind == "provider"}
    weights = {name: 1000 * provider_seconds(name) for name in providers}
    shards = scheduling.distribute(weights, provider_shards)
    if sorted(name for shard in shards for name in shard["members"]) != sorted(providers):
        raise ValueError("provider schedule differs from selection")
    groups = {f"provider-{i}": [providers[name] for name in shard["members"]]
              for i, shard in enumerate(shards, 1)}
    partitions = {"arm": {}, "feature": {}}
    for kind, modules, case in selection:
        if kind != "provider":
            partitions[kind].setdefault(modules, []).append(case)
    for kind, by_sources in partitions.items():
        for index, group in enumerate(by_sources.values(), 1):
            groups[f"{kind}-{index}"] = group
    return groups


def plan(root):
    return schedule(select(root))


def validate(group):
    if (not group or any(not c.commands or not c.required for c in group) or
            len({c.name for c in group}) != len(group) or
            len({c.directory for c in group}) != len(group)):
        raise ValueError("empty or duplicate assembly obligation")


def digest(group):
    payload = json.dumps([asdict(case) for case in group], sort_keys=True)
    return hashlib.sha256(payload.encode()).hexdigest()


def contracts(groups):
    """Bind every batch to its execution commands and required outputs."""
    return [dict(id=name, cases=[asdict(case) for case in group], assembly=digest(group))
            for name, group in groups.items()]


def matrix(obligations):
    """Hand the exact planned cases to Actions without a second scheduling job."""
    return {"include": [
        {"chunk": row["id"], "preset": row["cases"][0]["preset"], "digest": row["assembly"],
         "paths": "\n".join(c["directory"] + "/" for c in row["cases"])}
        for row in obligations if "cases" in row]}


def provider_fixtures(command):
    paths = [Path(command[i + 1]) for i, arg in enumerate(command) if arg == "--fixture"]
    if not paths or len(set(paths)) != len(paths):
        raise ValueError("missing or duplicate provider fixture")
    return paths


def prepare_providers(root, group, expected, *, allow_network=False):
    """Resolve the same explicit fixtures that the provider worker will link."""
    validate(group)
    if digest(group) != expected:
        raise ValueError("assembly plan changed after selection")
    assemblies = []
    for case in group:
        if case.preset or "--fixture" not in case.commands[0]:
            raise ValueError("expected provider fixtures")
        assemblies.extend(root / path for path in provider_fixtures(case.commands[0]))
    return dependencies.prepare_assemblies(root, assemblies, allow_network=allow_network)


def run_case(root, case, row, evidence):
    directory = root / case.directory
    if directory.exists() or directory.is_symlink():
        raise ValueError("assembly output must be fresh: " + case.directory)
    for index, argv in enumerate(case.commands):
        result = process.run(
            [sys.executable, *argv], cwd=root, env=os.environ,
            stage=case.name, log=evidence / case.name / f"{index}.log")
        row["exits"].append(result.returncode)
        if result.returncode:
            print(result.stdout, result.stderr, file=sys.stderr)
            return "CANCELLED" if result.returncode == 130 else "FAIL"
    missing = [file for file in case.required if not (
        (directory / file).is_file() and (directory / file).stat().st_size)]
    if missing:
        row["missing"] = missing
        print(case.name, "missing", missing, file=sys.stderr)
        return "MISSING"
    return "PASS"


def report_root(root, group, output):
    """Allow independent local workers to retain reports alongside CI's default."""
    output = root / "build" if output is None else Path(output)
    archive = output / "assembly-evidence.tgz"
    if (not output.is_absolute() or output.resolve() != output or
            archive.exists() or archive.is_symlink()):
        raise ValueError("expected an absolute report root with no existing archive")
    for case in group:
        folder = (root / case.directory).resolve()
        for path in (archive, output / "assembly-results"):
            if path.is_relative_to(folder) or folder.is_relative_to(path):
                raise ValueError("assembly reports cannot overlap case outputs")
    return output


def execute(root, group, expected, *, chunk="local", output=None):
    validate(group)
    if digest(group) != expected:
        raise ValueError("assembly plan changed after selection")
    evidence = report_root(root, group, output) / "assembly-results"
    evidence.mkdir(parents=True, exist_ok=False)
    results = [{"name": c.name, "status": "NOT_EXECUTED", "exits": []}
               for c in group]
    report = {"chunk": chunk, "digest": expected, "results": results,
              "source": os.environ.get("GITHUB_SHA"),
              "run_id": os.environ.get("GITHUB_RUN_ID"),
              "attempt": os.environ.get("GITHUB_RUN_ATTEMPT"),
              "plan": [asdict(case) for case in group]}
    path = evidence / "report.json"
    atomic_json(path, report)
    for case, row in zip(group, results, strict=True):
        print("Running", case.name, flush=True)
        try:
            row["status"] = run_case(root, case, row, evidence)
        except (OSError, ValueError) as error:
            row.update(status="FAIL", error=str(error))
            print(case.name, error, file=sys.stderr)
        atomic_json(path, report)
        if row["status"] == "CANCELLED":
            return 130
    return int(any(row["status"] != "PASS" for row in results))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="mode", required=True)
    commands.add_parser("plan")
    prepare = commands.add_parser("prepare", allow_abbrev=False)
    prepare.add_argument("--allow-network", action="store_true")
    run = commands.add_parser("run", allow_abbrev=False)
    run.add_argument("--output", type=Path, help="absolute report root (default: build)")
    for worker in (run, prepare):
        worker.add_argument("--chunk", required=True)
        worker.add_argument("--digest", required=True)
    args = parser.parse_args()
    groups = plan(ROOT)
    if args.mode == "plan":
        print("matrix=" + json.dumps(matrix(contracts(groups)), separators=(",", ":")))
        return 0
    if args.chunk not in groups:
        parser.error("unknown assembly chunk")
    if args.mode == "prepare":
        report = prepare_providers(ROOT, groups[args.chunk], args.digest,
                                   allow_network=args.allow_network)
        atomic_json(ROOT / "build/setup-dependencies.json", report)
        return 0
    return execute(ROOT, groups[args.chunk], args.digest, chunk=args.chunk, output=args.output)


if __name__ == "__main__":
    raise SystemExit(main())
