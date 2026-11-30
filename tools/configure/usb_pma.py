"""USB packet-memory policies in bytes, separate from FIFO controllers."""
from dataclasses import dataclass

from tools.configure.providers.common import fail, integer

MODE = "device-pma"
NOTIFY = "device-pma-bulk-notify"
EP1_TRANSFERS = {"device-pma-bulk": "bulk", NOTIFY: "bulk",
                 "device-pma-interrupt": "interrupt"}
MODES = frozenset((MODE, *EP1_TRANSFERS))
FIELDS = {"event_capacity", "clock_timeout_us", "irq_priority", "calls_os"}


@dataclass(frozen=True)
class PmaLayout:
    bytes: int
    table_bytes: int
    tx_offset: int
    rx_offset: int
    max_packet: int


@dataclass(frozen=True)
class PmaEp1Layout:
    tx_offset: int
    rx_offset: int
    max_packet: int
    activation_ops: str
    transfers: tuple[str, ...]


@dataclass(frozen=True)
class PmaEp2Layout:
    tx_offset: int
    max_packet: int


@dataclass(frozen=True)
class PmaPolicy:
    controller: str
    irq_name: str
    irq: int
    usb_hz: int
    core_hz: int
    apb1_hz: int
    pins: tuple
    resources: tuple
    layout: PmaLayout
    ep1_layout: PmaEp1Layout | None = None
    remote_wakeup: bool = False
    ep2_layout: PmaEp2Layout | None = None


def selected(provider, controller):
    """Select one distinct physical LP vector within the exact device view."""
    profiles = getattr(provider, "USB_PMA", ())
    if not profiles:
        return None
    hardware = provider.soc["controllers"].get(controller)
    if hardware is None:
        return None
    return next((policy for policy in profiles
                 if policy.controller == controller and
                 tuple(hardware["irq"]) == (policy.irq_name,)), None)


def validate_controller(item, policy):
    modes = [MODE]
    if policy.ep1_layout is not None:
        modes.extend(mode for mode, transfer in EP1_TRANSFERS.items()
                     if transfer in policy.ep1_layout.transfers
                     and (mode != NOTIFY or policy.ep2_layout is not None))
    expected = {
        "modes": modes, "irq": [policy.irq_name], "irq_numbers": [policy.irq],
        "pins": [pin for pin, _ in policy.pins],
        "resources": list(policy.resources),
        "clock_hz": policy.usb_hz, "pma_bytes": policy.layout.bytes,
    }
    if any(item.get(key) != value for key, value in expected.items()):
        fail("USB PMA facts differ from the reviewed route or byte layout")


def validate_selection(selection, route, provider, ram_size):
    policy = selected(provider, route["controller"])
    if (policy is None or route["controller"] != policy.controller or
            tuple((pin["pin"], pin["function"]) for pin in route["pins"]) != policy.pins):
        fail("USB PMA requires its reviewed pin and controller route")
    transfer = EP1_TRANSFERS.get(selection["mode"])
    if (transfer is not None and (policy.ep1_layout is None or
                                  transfer not in policy.ep1_layout.transfers)):
        fail("USB PMA has no reviewed EP1 transfer type for this controller")
    if selection["mode"] == NOTIFY and policy.ep2_layout is None:
        fail("USB PMA has no reviewed EP2 notification for this controller")
    remote = selection.get("remote_wakeup", False)
    if not isinstance(remote, bool) or (remote and (
            not policy.remote_wakeup or selection["mode"] != MODE)):
        fail("USB PMA remote_wakeup requires the reviewed control-only owner")
    supplied = set(selection) - {"id", "mode", "binding", "remote_wakeup"}
    if (supplied - FIELDS or not FIELDS - {"calls_os"} <= supplied or
            selection.get("calls_os", False) is not False):
        fail("USB PMA requires a ring, bounded startup and task-only IRQ")
    integer(selection["event_capacity"], 1, min(255, ram_size // 64),
            "USB PMA event capacity")
    integer(selection["clock_timeout_us"], 3, context="USB PMA startup budget")


def resolve_clock(provider, controller, clock):
    policy = selected(provider, controller)
    if (clock.get("pll48_hz"), clock.get("core_hz"), clock.get("apb1_hz")) != (
            policy.usb_hz, policy.core_hz, policy.apb1_hz):
        fail("USB PMA requires its reviewed USB, APB1 and Core clock combination")


def endpoint(request, controller):
    """Expose selected logical directions without FIFO fields."""
    number, direction = request["number"], request["direction"]
    if ("fifo_words" in request or type(number) is not int or
            direction not in ("in", "out") or type(request["max_packet"]) is not int):
        fail("USB PMA requires a selected direction and packet size without FIFO options")
    mode = controller["mode"]
    if mode == NOTIFY and number == 2 and direction == "in":
        transfer, size = "interrupt", controller["ep2_layout"].max_packet
    else:
        transfer = {0: "control", 1: EP1_TRANSFERS.get(mode)}.get(number)
        size = controller["pma_layout"].max_packet
    if transfer is None or request["transfer"] != transfer:
        fail("USB PMA requires its reviewed endpoint number and transfer")
    if request["max_packet"] != size:
        fail(f"USB PMA requires its reviewed {size}-byte endpoint packet size")
    return {**request}


def complete_plan(controller, children, claim):
    keys = {(item["number"], item["direction"]) for item in children}
    expected = {(0, "in"), (0, "out")}
    if controller["mode"] in EP1_TRANSFERS:
        expected |= {(1, "in"), (1, "out")}
    if controller["mode"] == NOTIFY:
        expected.add((2, "in"))
    if len(children) != len(expected) or keys != expected:
        if controller["mode"] == NOTIFY:
            fail("USB PMA CDC requires EP0, the selected EP1 pair and notification IN")
        fail("USB PMA requires one EP0 IN and one EP0 OUT plus the selected EP1 pair")
    for index, item in enumerate(children):
        item["endpoint_index"] = index
        claim("usb:" + controller["controller"] + ":endpoint:" +
              str(item["number"]) + ":" + item["direction"],
              item["id"], controller["mode"], controller["route"])
