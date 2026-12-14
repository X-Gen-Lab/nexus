"""Resolve an ESP-IDF hosted assembly and publish static Nexus port bindings."""

import argparse
from dataclasses import asdict, dataclass
import json
from pathlib import Path
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[2]
if __name__ == "__main__":
    sys.path.insert(0, str(ROOT))

from tools.configure.bundle import transaction
from tools.configure.metadata import snapshot
from tools.configure.providers.common import fail
from tools.configure.resource_graph import ResourcePlanIR, number, resolve
from tools.configure.validation import obj
from tools.esp_idf import emit
from tools.esp_idf.facts import Board, Runtime, read_json, reconcile

TARGETS = ("esp32c3", "esp32s3", "esp32", "esp32c6")
BOARDS = ROOT / "boards/espressif"
FACTS = ROOT / "soc/espressif/facts"


@dataclass(frozen=True)
class Binding:
    kind: str
    mode: str
    arguments: tuple[int | bool, ...]


@dataclass(frozen=True)
class HostedPlan:
    target: str
    board: str
    hardware: Board
    runtime: Runtime
    bindings: tuple[Binding, ...]
    resources: ResourcePlanIR
    assembly_sha256: str
    board_sha256: str
    soc_sha256: str
    sdkconfig_sha256: str


# Order is the acquisition order. Only fixed, reviewed SDK modes are admitted.
MODES = {
    "gpio": ("output", ("pin",), {}, ()),
    "uart": ("fifo", ("tx", "rx"), {"port": 1}, ("controller:UART1",)),
    "i2c": ("master", ("sda", "scl"), {"port": 0}, ("controller:I2C0",)),
    "spi": ("master", ("sclk", "mosi", "miso", "cs"), {"host": 2}, ("controller:SPI2",)),
    "pwm": ("low_speed", ("pin",), {"timer": 0, "channel": 0},
            ("ledc:low/timer0", "ledc:low/channel0")),
    "timer": ("gptimer", (), {"allocation": "idf_dynamic"}, ("idf_dynamic:gptimer",)),
    "exti": ("both_edges", ("pin",), {}, ("service:gpio_isr",)),
    "watchdog": ("twdt_user", (), {}, ("idf_dynamic:twdt_user",)),
}


def peripherals(data, hardware):
    claims, bindings = [], []
    for name, (mode, pins, fixed, keys) in MODES.items():
        if name not in data:
            continue
        row = data[name]
        extra = {"uart": {"baud"}, "i2c": {"address"}}.get(name, set())
        obj(row, {"mode", *pins, *fixed, *extra}, context=name)
        for key, value in dict(fixed, mode=mode).items():
            if type(row[key]) is not type(value) or row[key] != value:
                fail(f"{name}.{key} must be {value!r}")
        for key in keys:
            claims.append(dict(key=key, owner=name, mode=mode, source=name))
        args = []
        for field in pins:
            source = f"{name}.{field}"
            pin = number(row[field], 0, 48, source)
            if pin not in hardware.pins:
                fail(f"{source}: GPIO{pin} outside reviewed header pins")
            args.append(pin)
            claims.append(dict(key=f"pin:GPIO{pin}", owner=name, mode=mode, source=source))
        if name == "gpio":
            args.extend([True, False])
        elif name == "uart":
            args = [row["port"], *args, number(row["baud"], 9600, 115200, "uart.baud")]
        elif name == "i2c":
            args.append(number(row["address"], 8, 119, "i2c.address"))
        bindings.append(Binding(name, mode, tuple(args)))
    return tuple(bindings), resolve(claims)


def plan(target, config, board_path, sdkconfig):
    if target not in TARGETS:
        fail(f"Unsupported IDF target {target!r}")
    paths = (config, board_path, FACTS / (target + ".json"), sdkconfig)
    inputs, identities = zip(*(snapshot(path) for path in paths))
    data = tomllib.loads(inputs[0].decode("utf-8"))
    board, soc, sdk = map(read_json, inputs[1:])
    obj(data, {"schema", "target", "board", "pcb", "backend", "requires", "gpio", "uart"},
        set(MODES) - {"gpio", "uart"}, "assembly")
    number(data["schema"], 2, 2, "schema")
    if data["backend"] != "idf_freertos":
        fail("Hosted backend must be idf_freertos")
    hardware, runtime = reconcile(target, data, soc, board, sdk)
    if target == "esp32" and "i2c" in data:
        fail("ESP32 I2C requires implicit GPIO recovery in this IDF version")
    bindings, resources = peripherals(data, hardware)
    return HostedPlan(target, data["board"], hardware, runtime, bindings, resources,
                      *(item["sha256"] for item in identities))


def generate(target, config, sdkconfig, output, expected=None):
    with transaction(output, ".nx-idf", inputs=(config, sdkconfig, __file__),
                     packages=(BOARDS, FACTS), fail=fail) as pending:
        ir = plan(target, config, BOARDS / target / "board.json", sdkconfig)
        if expected is not None and expected != [item.kind for item in ir.bindings]:
            fail("Hosted provider selection changed. Reconfigure before rebuilding.")
        audit = dict(asdict(ir), backend="idf_freertos", schema=2, hil="not_executed")
        (pending / "resolved.json").write_text(
            json.dumps(audit, sort_keys=True, indent=2) + "\n", encoding="utf-8")
        (pending / "nx_idf_bindings.h").write_text(emit.header(ir), encoding="utf-8")
        (pending / "nx_idf_bindings.c").write_text(emit.source(ir), encoding="utf-8")
        (pending / ".nx-idf").touch()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--sdkconfig", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--expect-providers", nargs="+")
    args = parser.parse_args()
    try:
        generate(args.target, args.config, args.sdkconfig, args.output, args.expect_providers)
    except (OSError, ValueError) as error:
        parser.error(str(error))
