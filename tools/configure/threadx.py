"""Strict initial ThreadX policy; no FreeRTOS feature/profile substitution."""
from collections.abc import Mapping
from dataclasses import dataclass
from types import MappingProxyType

from tools.configure.records import Record
from tools.configure.validation import fail, integer


@dataclass(frozen=True)
class ThreadXKernelProfileIR(Record):
    """Immutable ThreadX decisions, independent of FreeRTOS policy fields."""
    backend: str
    profile: str
    tick_source: str
    tick_hz: int
    tick_reload: int | None
    max_priorities: int
    syscall_priority: int
    interrupt_mask: str
    kernel_policy: str
    kernel_port: str
    timer_process_in_isr: bool
    min_stack_bytes: int
    stack_alignment_bytes: int
    definitions: Mapping


PORTS = {"native": "linux/gnu", "cortex-m3": "cortex_m3/gnu",
         "cortex-m4": "cortex_m4/gnu"}
FIELDS = frozenset({"tick_source", "tick_hz", "max_priorities",
                    "interrupt_mask", "syscall_priority"})


def validate_platform(board, cpu):
    """A CPU port does not authorize arbitrary SoC/Board startup wiring."""
    support = board.get("backend_support", ()) if isinstance(board, Mapping) else ()
    if not isinstance(support, (list, tuple)) or "threadx" not in support:
        fail("Unsupported maintained ThreadX platform")
    port = PORTS.get(cpu.arch)
    if cpu.backend != "threadx" or port is None or cpu.irq.kernel_port != port:
        fail("Unsupported maintained ThreadX CPU port")


def resolve(choices, cpu, clock_hz):
    """Bind immutable static-object policy to one actual reviewed GNU port."""
    if cpu.backend != "threadx" or cpu.arch not in PORTS:
        fail("Unsupported maintained ThreadX CPU port")
    if choices is None:
        choices = {}
    if not isinstance(choices, Mapping):
        fail("ThreadX OS policy: expected object")
    unknown = choices.keys() - FIELDS
    if unknown:
        fail(f"ThreadX OS policy: unknown {sorted(unknown)}")
    integer(clock_hz, 1, 0xffffffff, "CPU clock Hz")
    native = cpu.arch == "native"
    source = choices.get("tick_source", "host" if native else "systick")
    if native:
        if source != "host":
            fail("ThreadX Linux requires the reviewed monotonic host Tick")
    elif not isinstance(source, str) or source not in {"systick", "external"}:
        fail("Unsupported ThreadX tick source")
    if cpu.arch == "cortex-m3" and source != "systick":
        fail("ThreadX Cortex-M3 requires the reviewed SysTick source")
    tick_hz = choices.get("tick_hz", 1000)
    integer(tick_hz, 1, 1000000, "ThreadX Tick Hz")
    if native and 1000000000 % tick_hz:
        fail("ThreadX host Tick needs an exact integer nanosecond period")
    priorities = choices.get("max_priorities", 32)
    integer(priorities, 32, 32, "ThreadX priorities")
    mask = choices.get("interrupt_mask", "none" if native else "basepri")
    if not isinstance(mask, str) or mask not in (
            {"none"} if native else {"basepri", "primask"}):
        fail("Unsupported ThreadX interrupt mask")
    if cpu.arch == "cortex-m3" and mask != "basepri":
        fail("ThreadX Cortex-M3 requires the reviewed BASEPRI policy")
    ceiling = choices.get("syscall_priority", 5 if mask == "basepri" else 0)
    integer(ceiling, 1 if mask == "basepri" else 0,
            cpu.irq.maximum_priority if mask == "basepri" else 0,
            "ThreadX syscall priority")
    reload = None
    if source == "systick":
        cycles, remainder = divmod(clock_hz, tick_hz)
        if remainder or not 2 <= cycles <= 0x1000000:
            fail("SysTick needs an exact frequency and reload in [1, 0xffffff]")
        reload = cycles - 1
    encoded = ceiling << (8 - cpu.irq.priority_bits) if mask == "basepri" else 0
    definitions = {
        "NEXUS_OS_TICK_HZ": tick_hz,
        "NEXUS_OS_EXTERNAL_TICK": int(source == "external"),
        "NEXUS_OS_HOST_TICK": int(source == "host"),
        "NEXUS_OS_SYSTICK_RELOAD": reload if reload is not None else 0,
        "NEXUS_OS_MAX_PRIORITIES": priorities,
        "NEXUS_OS_MIN_STACK_BYTES": 200,
        "NEXUS_OS_STACK_ALIGNMENT_BYTES": 8,
        "NEXUS_THREADX_TIMER_PROCESS_IN_ISR": 1,
        "NEXUS_THREADX_BASEPRI": encoded,
        "NEXUS_IRQ_KERNEL_POLICY": {"none": 0, "primask": 1, "basepri": 2}[mask],
    }
    return ThreadXKernelProfileIR(
        backend="threadx", profile="static", tick_source=source, tick_hz=tick_hz,
        tick_reload=reload, max_priorities=priorities, syscall_priority=ceiling,
        interrupt_mask=mask, kernel_policy=mask, kernel_port=PORTS[cpu.arch],
        timer_process_in_isr=True, min_stack_bytes=200, stack_alignment_bytes=8,
        definitions=MappingProxyType(definitions))


def editor_schema():
    """Only explicit fields accepted by resolve are editor-authorable."""
    return {"type": "object", "additionalProperties": False, "properties": {
        "tick_source": {"enum": ["host", "systick", "external"]},
        "tick_hz": {"type": "integer", "minimum": 1, "maximum": 1000000},
        "max_priorities": {"const": 32},
        "interrupt_mask": {"enum": ["none", "basepri", "primask"]},
        "syscall_priority": {"type": "integer", "minimum": 0, "maximum": 255},
    }}
