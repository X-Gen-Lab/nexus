"""Exact selected RMII storage, paired MDIO identity and cold owned effects.

The MAC bus-master domain is distinct from stream-DMA controller routes. PHY
presence, reset, clock, negotiation and network policy remain external facts.
"""
from dataclasses import dataclass

from tools.configure.providers.common import fail, integer


@dataclass(frozen=True)
class EthernetPolicy:
    """One SoC's reviewed RMII pins, clock, DMA memory and resources."""

    controller: str
    irq: int
    clock_hz: int
    pins: tuple
    resources: tuple
    alternate: int | None
    memory_region: str
    mii_pins: tuple = ()
    modes: tuple[str, ...] = ("raw-rmii", "raw-mii")
    interrupt: str | None = None
    checksum_offload: bool = True


NORMAL_PTP_MODE = "mii-vlan-tx-sg-ptp"
NORMAL_TX_SG_MODES = {"mii-vlan-tx-sg", NORMAL_PTP_MODE}
NORMAL_VLAN_MODES = {"mii-vlan", *NORMAL_TX_SG_MODES}

FIELDS = {"tx_count", "rx_count", "rx_storage_bytes", "address",
          "init_timeout_us", "drain_timeout_us", "irq_priority", "calls_os"}


def mii_selected(mode):
    return mode in NORMAL_VLAN_MODES or mode in {"raw-mii", "mii-vlan-sg-ptp"}


def enhanced_frames(kind, mode):
    return kind == "eth_frames" and mode not in NORMAL_VLAN_MODES


def tx_fragments(mode, count):
    if mode in NORMAL_TX_SG_MODES:
        return min(count, 4)
    return count if enhanced_frames("eth_frames", mode) else 1


def hardware_timestamps(kind, mode):
    return enhanced_frames(kind, mode) or (
        kind == "eth_frames" and mode == NORMAL_PTP_MODE)


def validate_soc(soc, provider):
    actual = {name for name, item in soc["controllers"].items()
              if item["kind"] == "eth"}
    if not actual:
        return
    hardware = getattr(provider, "ETHERNET", None)
    expected = hardware.controller if hardware is not None else None
    if actual != {expected}:
        fail("Ethernet controller differs from its reviewed implementation")
    item = soc["controllers"][expected]
    vector = hardware.interrupt or expected
    numbers = item.get("irq_numbers")
    if isinstance(numbers, dict):
        numbers = [numbers.get(vector)] if set(numbers) == {vector} else None
    pins = list(dict.fromkeys(pin for pin, _ in
                             hardware.pins + hardware.mii_pins))
    if (item["modes"] != list(hardware.modes) or item["irq"] != [vector] or
            numbers != [hardware.irq] or
            type(item.get("clock_hz")) is not int or item["clock_hz"] != hardware.clock_hz or
            item["pins"] != pins or
            item.get("resources") != list(hardware.resources)):
        fail("Ethernet IRQ, HCLK, pins or lease facts differ from the SDK")


def validate_selection(selection, route, provider, ram_size):
    if not (FIELDS - {"calls_os"}).issubset(selection):
        fail("Ethernet requires exact storage, address, finite deadlines and IRQ")
    mode = selection["mode"]
    enhanced = enhanced_frames(route["kind"], mode)
    checksum = selection.get("checksum_offload", False)
    if type(checksum) is not bool:
        fail("Ethernet checksum_offload must be boolean")
    if checksum and (route["kind"] != "eth_frames" or
                     not provider.ETHERNET.checksum_offload):
        fail("Ethernet checksum_offload requires an offload-capable mode")
    for key in ("tx_count", "rx_count"):
        # Linked budgets also account for slots, buffers and provider state.
        integer(selection[key], 1, ram_size // (32 if enhanced else 16),
                "Ethernet " + key)
    minimum = 64 if enhanced else 1522 if mode in NORMAL_VLAN_MODES else 1518
    size = integer(selection["rx_storage_bytes"], minimum, 8191,
                   "Ethernet RX storage bytes")
    if size % 4 or selection["rx_count"] * size > ram_size:
        fail("Ethernet RX storage requires aligned rows within reviewed SRAM")
    if enhanced and selection["rx_count"] * size < 1522:
        fail("Ethernet SG RX requires whole-frame capacity including FCS")
    for key in ("init_timeout_us", "drain_timeout_us"):
        integer(selection[key], 1, context="Ethernet " + key)
    address = selection["address"]
    if not isinstance(address, list) or len(address) != 6:
        fail("Ethernet address requires six explicit byte values")
    for byte in address:
        integer(byte, 0, 255, "Ethernet address byte")
    if address[0] & 1 or not any(address):
        fail("Ethernet address requires nonzero unicast product policy")
    hardware = getattr(provider, "ETHERNET", None)
    pins = hardware.mii_pins if hardware is not None and mii_selected(mode) else (
        hardware.pins if hardware is not None else ())
    if (hardware is None or route["controller"] != hardware.controller or
            [(pin["pin"], pin["function"]) for pin in route["pins"]]
            != list(pins) or
            any(pin.get("af") != hardware.alternate for pin in route["pins"])):
        fail("Ethernet requires its exact reviewed MII or RMII pad route")


def resolve_counter_domains(controllers):
    """Allocate one assembly namespace for selected physical MAC/PTP counters.

    IRQ/acquire observations use the core clock and never allocate a counter.
    A future hardware timestamp mechanism must join this same namespace rather
    than deriving a potentially colliding domain from its public-kind ID.
    """
    counters = sorted({("mac-ptp", item["controller"]) for item in controllers
                       if hardware_timestamps(item["kind"], item["mode"])})
    domains = {counter: index + 1 for index, counter in enumerate(counters)}
    for item in controllers:
        if item["kind"] == "eth_frames":
            item["clock_domain"] = domains.get(("mac-ptp", item["controller"]), 0)


def controller_editor_schema(schema):
    """Complete this category through the sole authored schema composer."""
    schema["properties"]["address"] = {
        "type": "array", "minItems": 6, "maxItems": 6,
        "items": {"type": "integer", "minimum": 0, "maximum": 255}}
