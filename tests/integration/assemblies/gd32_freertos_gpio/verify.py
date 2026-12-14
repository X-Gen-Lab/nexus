"""Inspect a named-board ARM ELF, its actual vector words and timebase calls."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT))
from tools.measurement.elf import Elf32
from tools.measurement.resources import validate_elf_configuration


BOARDS = {
    "gd32f403z-eval": ("GD32F403ZET6", 8000000),
    "gd32f470-liangshan": ("GD32F470ZGT6", 16000000),
}
KERNEL = {"nx_os_run", "nx_task_start", "nx_sleep_until", "xTaskCreateStatic",
          "vTaskStartScheduler", "xPortStartScheduler", "nx_freertos_kernel_tick_handler"}
CORE_VECTORS = {11: "SVC_Handler", 14: "PendSV_Handler", 15: "SysTick_Handler"}
# Keep the exact -Os clone name so objdump also checks its fault path.
TIMEBASE_CALLS = {"TIMER1_IRQHandler", "nx_gd_timer1_park.constprop.0",
                  "nx_arch_dsb", "nx_arch_isb", "nx_arch_irq_save",
                  "nx_fault_observe", "timer_interrupt_flag_get",
                  "timer_interrupt_flag_clear", "timer_interrupt_disable"}


def timebase_calls(objdump, image):
    """Reject new direct or indirect descendants of the priority-zero handler."""
    pending, seen = {"TIMER1_IRQHandler"}, set()
    while pending:
        name = pending.pop()
        seen.add(name)
        asm = subprocess.check_output([objdump, "-d", "--disassemble=" + name,
                                       str(image)], text=True)
        if f"<{name}>:" not in asm:
            raise ValueError(f"Cannot inspect TIMER1 descendant {name}")
        for line in asm.splitlines():
            fields = line.split("\t")
            if len(fields) < 4:
                continue
            opcode, operands = fields[2].strip().split(".")[0], fields[3].strip()
            if opcode == "bx" and operands == "lr":
                continue
            if opcode == "tbb" or opcode == "tbh" or (
                    opcode in ("mov", "ldr") and operands.startswith("pc,")):
                raise ValueError(f"Indirect dispatch in TIMER1 descendant {name}: {line}")
            if not re.fullmatch(r"b(?:l|lx|x|eq|ne|cs|cc|mi|pl|vs|vc|hi|ls|ge|lt|gt|le)?|cbn?z", opcode):
                continue
            target = re.search(r"<([^>+]+)(?:\+[^>]*)?>", operands)
            if target is None or target[1] not in TIMEBASE_CALLS:
                raise ValueError(f"Unreviewed TIMER1 transfer in {name}: {line}")
            if target[1] not in seen:
                pending.add(target[1])
    return sorted(seen)


def inspect(build, objdump):
    selection, = build.rglob("resolved.json")
    config = json.loads(selection.read_text())
    part, core_hz = BOARDS[config["board"]]
    if config["part"] != part or config["clock"]["core_hz"] != core_hz:
        raise ValueError("Unexpected part or core clock")
    image, = (build / "bin").glob("*.elf")
    elf = Elf32(image.read_bytes())
    validate_elf_configuration(elf, config)
    if elf.symbol("__nx_heap_start") != elf.symbol("__nx_heap_end"):
        raise ValueError("Expected zero reserved heap")
    records = {s["name"]: s for s in elf.defined_symbols if s["binding"] in (1, 2)}
    section, = [s for s in elf.sections if s["name"] == ".isr_vector"]
    freertos = config["backend"] == "freertos"
    if not freertos and config["backend"] != "baremetal":
        raise ValueError("Unexpected backend")
    vector_addresses = {}
    for index, name in {**CORE_VECTORS, 16 + 28: "TIMER1_IRQHandler"}.items():
        pointer, = struct.unpack_from("<I", elf.data, section["offset"] + 4 * index)
        expected = records[name]
        strong = freertos or name == "TIMER1_IRQHandler"
        if (pointer != expected["value"] or expected["binding"] != (1 if strong else 2) or
                (strong and pointer == (elf.symbol("Default_Handler") | 1)) or
                (not strong and pointer != (elf.symbol("Default_Handler") | 1))):
            raise ValueError(f"Incorrect owner or vector for {name}")
        vector_addresses[name] = hex(pointer)
    if freertos:
        if any(symbol not in records or records[symbol]["binding"] != 1 for symbol in KERNEL):
            raise ValueError("Missing strong static kernel/task entry point")
        policy = config["kernel_profile"]
        if (policy["kernel_port"], policy["profile"], policy["tick_source"], policy["tick_hz"],
                policy["tick_reload"], policy["syscall_priority"]) != (
                "GCC/ARM_CM4F", "minimal", "systick", 1000, core_hz // 1000 - 1, 5):
            raise ValueError("Incorrect CM4F SysTick or interrupt policy")
    elif KERNEL.intersection(records) or any(n.startswith("nx_freertos_") for n in records):
        raise ValueError("Kernel symbol leaked into the bare-metal ELF")
    if {"pvPortMalloc", "vPortFree", "xTaskCreate"}.intersection(records):
        raise ValueError("Dynamic kernel allocation linked")
    return dict(part=part, backend=config["backend"], vectors=vector_addresses,
                timer_calls=timebase_calls(objdump, image), physical_status="not_executed",
                elf_sha256=hashlib.sha256(elf.data).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, nargs="+")
    parser.add_argument("--objdump", default="arm-none-eabi-objdump")
    args = parser.parse_args()
    print(json.dumps([inspect(b, args.objdump) for b in args.build], indent=2))
