"""Immutable domain contracts assembled from explicit package facts.

This module chooses no MCU family, imports no family adapter and emits no C.
Its values reuse the existing narrow protocol contracts; package/route validation
and concrete C owners independently establish actual device and mode support.
"""
from collections.abc import Mapping
from dataclasses import dataclass, field
from types import MappingProxyType

from tools.configure.dependencies import use_policy
from tools.configure.generation.calls import Symbol
from tools.configure.policies.bxcan import BxCanPolicy, BxCanTransport
from tools.configure.ethernet import EthernetPolicy
from tools.configure.providers.common import EndpointPolicy, fail, integer
from tools.configure.records import freeze
from tools.configure.pinmux import FixedRoutePinMuxPolicy, PinMuxPolicy, load_pinmux_policy
from tools.configure.stream_profiles import StreamGeometry
from tools.configure.timer_advanced import TimerBinding, TimerPolicy, TimerRoute
from tools.configure.uart_formats import UartFormatPolicy
from tools.configure.usb_device import UsbDevicePolicy
from tools.configure.usb_pma import EP1_TRANSFERS, PmaEp1Layout, PmaEp2Layout, PmaLayout, PmaPolicy


def _fields(value, required, optional=()):
    if (not isinstance(value, Mapping) or not set(required).issubset(value) or
            set(value) - set(required) - set(optional)):
        fail("Domain policy requires exact named fields")


def _boolean(value, name):
    if type(value) is not bool:
        fail("Domain " + name + " requires a boolean")
    return value


def _names(values, name, *, symbols=False, empty=True):
    if (not isinstance(values, (tuple, list)) or (not empty and not values) or
            any(not isinstance(value, str) or not value for value in values) or
            len(set(values)) != len(values)):
        fail("Domain " + name + " requires distinct explicit names")
    if symbols:
        for value in values:
            Symbol(value)
    return tuple(values)


def _pins(values, width, pinmux):
    if not isinstance(values, (tuple, list)):
        fail("Domain pins require an ordered list")
    pins = []
    for value in values:
        if (not isinstance(value, (tuple, list)) or len(value) != width or
                any(not isinstance(item, str) or not item for item in value[:2])):
            fail("Domain pin requires wire/function and optional alternate")
        if width == 3:
            pinmux.validate(value[2], "Domain alternate selector")
        pins.append(tuple(value))
    if len(set(pins)) != len(pins):
        fail("Domain pin route contains duplicate signals")
    return tuple(pins)


def _uart(value):
    _fields(value, {"words", "irq_probe", "byte_frames"}, {"fifo"})
    frames = []
    if not isinstance(value["byte_frames"], (tuple, list)):
        fail("Domain UART byte frames require an ordered list")
    for frame in value["byte_frames"]:
        if (not isinstance(frame, (tuple, list)) or len(frame) != 2 or
                type(frame[0]) is not int or not 5 <= frame[0] <= 9 or
                type(frame[1]) is not str or
                frame[1] not in {"none", "even", "odd"}):
            fail("Domain UART byte frame requires reviewed payload/parity")
        frames.append(tuple(frame))
    if len(set(frames)) != len(frames):
        fail("Domain UART byte frames must be distinct")
    fifo = value.get("fifo")
    if fifo is not None:
        if not isinstance(fifo, (tuple, list)) or len(fifo) != 2:
            fail("Domain UART FIFO requires controller and exact capacity")
        Symbol(fifo[0])
        integer(fifo[1], 1, context="Domain UART FIFO capacity")
        fifo = tuple(fifo)
    return UartFormatPolicy(fifo, _names(value["words"], "UART word controllers",
        symbols=True), _boolean(value["irq_probe"], "UART IRQ probe"), tuple(frames))


def _can(value, soc):
    if not isinstance(value, Mapping) or "transport" not in value:
        fail("CAN policy requires explicit reviewed transport bindings")
    _fields(value, {"model", "fifo_order_supported", "transport"}, {"operations"})
    if value["model"] != "bxcan":
        fail("Unsupported CAN IP policy model")
    from tools.configure.policies.bxcan import domain_topology
    controllers, _ = domain_topology(soc)
    transports = value["transport"]
    if not isinstance(transports, Mapping) or set(transports) != set(controllers):
        fail("CAN transport must cover the exact physical controllers")
    allowed = _names(value.get("operations", ["normal", "loopback", "silent-loopback"]),
                     "CAN reviewed operations")
    if not allowed or not set(allowed) <= {"normal", "loopback", "silent-loopback"}:
        fail("CAN reviewed operations contain an unknown mode")
    return controllers, BxCanPolicy(
        operations=allowed, fifo_order_supported=_boolean(value["fifo_order_supported"], "CAN FIFO order"),
        transports=MappingProxyType({name: BxCanTransport.from_validated(row)
                                    for name, row in transports.items()}))


def _usb_endpoint_sets(value, endpoint_numbers):
    if not isinstance(value, (tuple, list)):
        fail("Domain USB endpoint sets must be an ordered list")
    plans = []
    for plan in value:
        if not isinstance(plan, (tuple, list)) or not plan:
            fail("Domain USB data endpoint set must contain directions")
        endpoints = {}
        for row in plan:
            if not isinstance(row, (tuple, list)) or len(row) != 3:
                fail("Domain USB endpoint requires number, direction and transfer")
            raw_number, direction, transfer = row
            number = integer(raw_number, 1, endpoint_numbers - 1,
                             "Domain USB data endpoint number")
            if (direction not in ("in", "out") or
                    transfer not in ("bulk", "interrupt", "isochronous") or
                    (number, direction) in endpoints):
                fail("Domain USB data endpoint requires a distinct reviewed direction")
            endpoints[number, direction] = transfer
        plans.append(frozenset((number, direction, transfer)
                               for (number, direction), transfer in endpoints.items()))
    if len(set(plans)) != len(plans):
        fail("Domain USB endpoint sets must be distinct")
    return tuple(plans)


def _usb(value, pinmux, *, additional=False):
    _fields(value, {"controller", "irq", "clock_hz", "fifo_words",
                    "endpoint_numbers", "pins", "resources"},
            {"modes", "irq_name", "vbus_sensing", "endpoint_sets"} | (set() if additional else {"additional"}))
    Symbol(value["controller"])
    modes = _names(value.get("modes", ["device-fs", "otg-fs"]), "USB device modes")
    supported = {"device-hs-fs", "device-hs-ulpi"} if additional else {"device-fs", "otg-fs"}
    if not modes or not set(modes) <= supported:
        fail("USB FS requires reviewed Device or managed role modes")
    irq_name = value.get("irq_name")
    if irq_name is not None:
        Symbol(irq_name)
    endpoint_numbers = integer(value["endpoint_numbers"], 1,
                               context="Domain USB endpoint numbers")
    endpoint_sets = (_usb_endpoint_sets(value["endpoint_sets"], endpoint_numbers)
                     if "endpoint_sets" in value else None)
    return UsbDevicePolicy(value["controller"],
        integer(value["irq"], context="Domain USB IRQ"),
        integer(value["clock_hz"], 1, context="Domain USB clock"),
        integer(value["fifo_words"], 1, context="Domain USB FIFO words"),
        endpoint_numbers,
        _pins(value["pins"], 3, pinmux), _names(value["resources"], "USB resources"),
        modes, irq_name, _boolean(value.get("vbus_sensing", False), "USB VBUS sensing"),
        endpoint_sets, tuple(_usb(row, pinmux, additional=True) for row in value.get("additional", ())))


def _usb_pma(value, pinmux):
    optional = {"ep1_layout", "ep2_layout", "remote_wakeup"}
    _fields(value, set(PmaPolicy.__dataclass_fields__) - optional, optional)
    Symbol(value["controller"])
    Symbol(value["irq_name"])
    raw = value["layout"]
    _fields(raw, PmaLayout.__dataclass_fields__)
    layout = PmaLayout(*(integer(raw[member], 1, 512, "USB PMA " + member)
                         for member in PmaLayout.__dataclass_fields__))
    if (layout.table_bytes % 8 or layout.max_packet != 64 or
            layout.tx_offset % 2 or layout.rx_offset % 2 or
            not layout.table_bytes <= layout.tx_offset or
            layout.tx_offset + layout.max_packet > layout.rx_offset or
            layout.rx_offset + layout.max_packet > layout.bytes):
        fail("USB PMA requires aligned, nonoverlapping packet ranges")
    ep1 = value.get("ep1_layout")
    extension = None
    if ep1 is not None:
        _fields(ep1, PmaEp1Layout.__dataclass_fields__)
        Symbol(ep1["activation_ops"])
        tx = integer(ep1["tx_offset"], 1, layout.bytes, "USB PMA EP1 TX offset")
        rx = integer(ep1["rx_offset"], 1, layout.bytes, "USB PMA EP1 RX offset")
        size = integer(ep1["max_packet"], 64, 64, "USB PMA EP1 packet bytes")
        if (tx % 2 or rx % 2 or tx < layout.rx_offset + layout.max_packet or
                tx + size > rx or rx + size > layout.bytes):
            fail("USB PMA EP1 layout may not overlap another endpoint")
        transfers = _names(ep1["transfers"], "USB PMA EP1 transfers", empty=False)
        if not set(transfers) <= set(EP1_TRANSFERS.values()):
            fail("USB PMA EP1 transfers must use reviewed single-buffer types")
        extension = PmaEp1Layout(tx, rx, size, ep1["activation_ops"], transfers)
    ep2 = value.get("ep2_layout")
    notification = None
    if ep2 is not None:
        _fields(ep2, PmaEp2Layout.__dataclass_fields__)
        tx = integer(ep2["tx_offset"], 1, layout.bytes, "USB PMA EP2 TX offset")
        size = integer(ep2["max_packet"], 8, 8, "USB PMA EP2 packet bytes")
        if (extension is None or "bulk" not in extension.transfers or
                layout.table_bytes < 24 or tx % 2 or
                tx < extension.rx_offset + extension.max_packet or
                tx + size > layout.bytes):
            fail("USB PMA EP2 notification requires a disjoint IN area after the Bulk pair")
        notification = PmaEp2Layout(tx, size)
    return PmaPolicy(value["controller"], value["irq_name"],
        integer(value["irq"], context="USB PMA IRQ"),
        *(integer(value[member], 1, context="USB PMA " + member)
          for member in ("usb_hz", "core_hz", "apb1_hz")),
        _pins(value["pins"], 2, pinmux),
        _names(value["resources"], "USB PMA resources", empty=False), layout, extension,
        _boolean(value.get("remote_wakeup", False), "USB PMA remote wakeup"),
        notification)


def _ethernet(value, pinmux):
    _fields(value, {"controller", "irq", "clock_hz", "pins", "resources",
                    "alternate", "memory_region"}, {"mii_pins", "modes", "interrupt", "checksum_offload"})
    Symbol(value["controller"])
    Symbol(value["memory_region"])
    modes = _names(value.get("modes", ("raw-rmii", "raw-mii")), "Ethernet modes")
    if not modes or not set(modes) <= {"raw-rmii", "raw-rmii-msc", "raw-rmii-wum", "raw-mii"}:
        fail("Ethernet requires its reviewed raw port modes")
    interrupt = value.get("interrupt")
    if interrupt is not None:
        Symbol(interrupt)
    checksum = value.get("checksum_offload", True)
    if type(checksum) is not bool:
        fail("Ethernet checksum_offload policy must be boolean")
    return EthernetPolicy(value["controller"],
        integer(value["irq"], context="Domain Ethernet IRQ"),
        integer(value["clock_hz"], 1, context="Domain Ethernet clock"),
        _pins(value["pins"], 2, pinmux), _names(value["resources"], "Ethernet resources"),
        pinmux.validate(value["alternate"], "Domain Ethernet alternate selector"),
        value["memory_region"], _pins(value.get("mii_pins", ()), 2, pinmux),
        modes, interrupt, checksum)


def _timers(values, pinmux):
    if not isinstance(values, (tuple, list)) or not values:
        fail("Domain timers require explicit bindings")
    bindings, keys = [], set()
    for value in values:
        _fields(value, {"kind", "controller", "vector", "irq", "clock_hz",
                        "routes", "resources"}, {"clock_profiles"})
        if value["kind"] not in {"timer_capture", "advanced_pwm"}:
            fail("Domain timer kind has no maintained public contract")
        for name in ("controller", "vector"):
            Symbol(value[name])
        key = value["kind"], value["controller"]
        if key in keys:
            fail("Duplicate domain timer binding")
        keys.add(key)
        routes, connections = [], set()
        if not isinstance(value["routes"], (tuple, list)) or not value["routes"]:
            fail("Domain timer requires selected channel routes")
        for route in value["routes"]:
            _fields(route, {"channel", "pins"})
            channel = integer(route["channel"], 1, 4, "Domain timer channel")
            fixed = isinstance(pinmux, FixedRoutePinMuxPolicy)
            pins = _pins(route["pins"], 2 if fixed else 3, pinmux)
            if fixed:
                pins = tuple((*pin, None) for pin in pins)
            connection = channel, pins
            if connection in connections:
                fail("Duplicate domain timer channel route")
            connections.add(connection)
            routes.append(TimerRoute(channel, pins))
        bindings.append(TimerBinding(value["kind"], value["controller"],
            value["vector"], integer(value["irq"], context="Domain timer IRQ"),
            integer(value["clock_hz"], 1, context="Domain timer clock"),
            tuple(routes), _names(value["resources"], "timer resources"),
            _names(value.get("clock_profiles", ()), "timer clock profiles")))
    return TimerPolicy(tuple(bindings))


def _endpoints(value):
    _fields(value, (), {"spi_transaction", "spi_dma", "model_async_echo",
                        "spi_lsb_first", "i2c_ten_bit", "spi_transaction_ops",
                        "spi_dma_owner"})
    result = {name: _boolean(item, "endpoint " + name)
              for name, item in value.items()
              if name not in {"spi_dma", "spi_dma_owner", "spi_transaction_ops"}}
    if "spi_transaction_ops" in value:
        result["spi_transaction_ops"] = Symbol(value["spi_transaction_ops"])
    if "spi_dma_owner" in value:
        owner = value["spi_dma_owner"]
        _fields(owner, {"contains", "attach_wake"})
        result["spi_dma_owner"] = (Symbol(owner["contains"]), Symbol(owner["attach_wake"]))
    dma = value.get("spi_dma")
    if dma is not None:
        _fields(dma, {"controllers", "mode"})
        if not isinstance(dma["mode"], str) or not dma["mode"]:
            fail("Domain SPI DMA requires one explicit mode")
        result["spi_dma"] = (_names(dma["controllers"], "SPI DMA controllers",
                                    symbols=True, empty=False), dma["mode"])
    return EndpointPolicy(**result)


def _capabilities(value, soc):
    booleans = {"pin_electrical": "PIN_ELECTRICAL", "timebase_alarm": "TIMEBASE_ALARM",
                "spi_requires_endpoint": "SPI_REQUIRES_ENDPOINT"}
    positive = {"flash_program_unit": "FLASH_PROGRAM_UNIT",
                "flash_input_alignment": "FLASH_INPUT_ALIGNMENT",
                "offset_image_alignment": "OFFSET_IMAGE_ALIGNMENT",
                "timebase_min_core_hz": "TIMEBASE_MIN_CORE_HZ",
                "timebase_max_tick_hz": "TIMEBASE_MAX_TICK_HZ"}
    _fields(value, (), {*booleans, *positive, "offset_image_vector_symbol",
                        "offset_image_parts", "public_formats", "classic_can_mailboxes"})
    result = {booleans[name]: _boolean(item, name) if name in booleans else item
              for name, item in value.items() if name in booleans}
    for name, target in positive.items():
        if name in value:
            result[target] = integer(value[name], 1, context="Domain " + name)
    if ({"timebase_min_core_hz", "timebase_max_tick_hz"} & value.keys() and
            value.get("timebase_alarm") is not True):
        fail("Domain timebase clock limits require a maintained alarm")
    if "offset_image_vector_symbol" in value:
        Symbol(value["offset_image_vector_symbol"])
        result["OFFSET_IMAGE_VECTOR_SYMBOL"] = value["offset_image_vector_symbol"]
    if "offset_image_parts" in value:
        parts = _names(value["offset_image_parts"], "offset image parts", empty=False)
        if (not {"offset_image_alignment", "offset_image_vector_symbol"} <= value.keys() or
                not set(parts) <= soc.get("variants", {}).keys()):
            fail("Domain offset images require reviewed exact parts and vector facts")
        result["OFFSET_IMAGE_PARTS"] = frozenset(parts)
    if "public_formats" in value:
        result["PUBLIC_FORMATS"] = frozenset(_names(value["public_formats"], "public formats"))
    if "classic_can_mailboxes" in value:
        result["CLASSIC_CAN_MAILBOXES"] = integer(value["classic_can_mailboxes"], 1,
                                                 context="Classic CAN mailboxes")
    return result


def _dma(value):
    _fields(value, {"vector", "engines", "lanes", "requests"}, {"transfers"})
    Symbol(value["vector"])
    topology = []
    for name in ("engines", "lanes", "requests"):
        values = value[name]
        if not isinstance(values, (tuple, list)) or not values:
            fail("Domain DMA topology requires explicit numeric lanes")
        numbers = tuple(integer(item, context="Domain DMA " + name) for item in values)
        if len(set(numbers)) != len(numbers):
            fail("Duplicate domain DMA topology value")
        topology.append(numbers)
    return value["vector"], (frozenset(topology[0]), topology[1], topology[2])


@dataclass(frozen=True)
class DomainPolicies:
    """Selected protocol capabilities; absent facts grant no optional domain."""

    PINMUX_POLICY: PinMuxPolicy | None = None
    UART_WIRE: Mapping | None = None
    SPI_FRAMES: Mapping | None = None
    UART_FORMATS: UartFormatPolicy = field(default_factory=UartFormatPolicy)
    STREAM_GEOMETRY: StreamGeometry | None = None
    CAN_INTEGRATION: BxCanPolicy | None = None
    CAN_CONTROLLERS: tuple[str, ...] = ()
    USB_DEVICE: UsbDevicePolicy | None = None
    USB_PMA: tuple[PmaPolicy, ...] = ()
    USB_CONTROLLER: str | None = None
    ETHERNET: EthernetPolicy | None = None
    ETH_CONTROLLER: str | None = None
    TIMER_ADVANCED: TimerPolicy | None = None
    ADC_GROUP: object | None = None
    CAPTURE_AUDIO: object | None = None
    EXTERNAL_BUS: object | None = None
    GPIO_PHASE: object | None = None
    SAI: object | None = None
    WAVEFORM: object | None = None
    COUPLED_IO: object | None = None
    SELECTION: object | None = None
    DAC_TRIGGERS: Mapping = field(default_factory=lambda: MappingProxyType({}))
    PLATFORM: object | None = None
    EXTERNAL_MEMORY: object | None = None
    PACKET: object | None = None
    HEADER: object | None = None
    PUBLIC_FORMATS: frozenset[str] = frozenset()
    CLASSIC_CAN_MAILBOXES: int | None = None
    ENDPOINT_POLICY: EndpointPolicy = field(default_factory=EndpointPolicy)
    LIMITS: Mapping = field(default_factory=lambda: MappingProxyType({}))
    PIN_ELECTRICAL: bool = False
    TIMEBASE_ALARM: bool = False
    TIMEBASE_MIN_CORE_HZ: int = 0
    TIMEBASE_MAX_TICK_HZ: int = 1_000_000
    SPI_REQUIRES_ENDPOINT: bool = True
    FLASH_PROGRAM_UNIT: int = 1
    FLASH_INPUT_ALIGNMENT: int = 1
    OFFSET_IMAGE_ALIGNMENT: int = 1
    OFFSET_IMAGE_VECTOR_SYMBOL: str | None = None
    OFFSET_IMAGE_PARTS: frozenset[str] | None = None
    DMA_VECTOR: str | None = None
    DMA_TOPOLOGY: tuple = (frozenset(), (), ())
    FIXED_CHANNEL_DMA: object | None = None
    DMA_TRANSFERS: Mapping | None = None
    shared_irqs: Mapping = field(default_factory=lambda: MappingProxyType({}))
    clock: object | None = None

    @classmethod
    def from_validated(cls, package, soc, bindings_document, *, pinmux=None):
        """Load explicit domain data; never infer behavior from a vendor name."""
        del package
        if pinmux is None and "pinmux_policy" in bindings_document:
            pinmux = load_pinmux_policy(bindings_document["pinmux_policy"])
        value = bindings_document.get("domains")
        if value is None:
            return cls(PINMUX_POLICY=pinmux)
        _fields(value, {"schema_version"}, {"uart_formats", "uart_wire", "spi_frames", "stream_geometry",
            "can", "usb_device", "usb_pma", "ethernet", "timers", "endpoints", "limits",
            "capabilities", "dma", "shared_irqs", "clock", "adc_group",
            "capture_audio", "external_bus", "gpio_phase", "sai", "waveform",
            "selection", "platform", "startup_memory", "packet", "headers",
            "dac_triggers", "coupled_io"})
        if type(value["schema_version"]) is not int or value["schema_version"] != 1:
            fail("Unsupported domain policy schema")
        result = {"PINMUX_POLICY": pinmux}
        if "uart_formats" in value:
            result["UART_FORMATS"] = _uart(value["uart_formats"])
        if "uart_wire" in value:
            from tools.configure import uart_wires
            uart_wires.validate_policy(value["uart_wire"])
            result["UART_WIRE"] = freeze(value["uart_wire"])
        if "spi_frames" in value:
            from tools.configure import spi_frames
            spi_frames.validate_policy(value["spi_frames"])
            result["SPI_FRAMES"] = freeze(value["spi_frames"])
        if "stream_geometry" in value:
            geometry = value["stream_geometry"]
            _fields(geometry, StreamGeometry.__dataclass_fields__)
            result["STREAM_GEOMETRY"] = StreamGeometry(**{
                name: integer(item, 0 if name == "spare_blocks" else 1,
                              context="Domain stream " + name)
                for name, item in geometry.items()})
        if "can" in value:
            controllers, policy = _can(value["can"], soc)
            result.update(CAN_CONTROLLERS=controllers, CAN_INTEGRATION=policy)
        if "usb_device" in value:
            result["USB_DEVICE"] = _usb(value["usb_device"], pinmux)
            result["USB_CONTROLLER"] = result["USB_DEVICE"].controller
        if "usb_pma" in value:
            rows = value["usb_pma"]
            if not isinstance(rows, (tuple, list)) or not rows:
                fail("USB PMA requires one or more reviewed policies")
            profiles = tuple(_usb_pma(row, pinmux) for row in rows)
            if len({(row.controller, row.irq_name) for row in profiles}) != len(profiles):
                fail("Duplicate USB PMA controller and IRQ identity")
            result["USB_PMA"] = profiles
        if "ethernet" in value:
            result["ETHERNET"] = _ethernet(value["ethernet"], pinmux)
            result["ETH_CONTROLLER"] = result["ETHERNET"].controller
        if "timers" in value:
            result["TIMER_ADVANCED"] = _timers(value["timers"], pinmux)
        if "endpoints" in value:
            result["ENDPOINT_POLICY"] = _endpoints(value["endpoints"])
        if "limits" in value:
            limits = value["limits"]
            if not isinstance(limits, Mapping):
                fail("Domain limits require named numeric facts")
            for name, bound in limits.items():
                Symbol(name)
                for item in bound if isinstance(bound, (list, tuple)) else (bound,):
                    integer(item, context="Domain " + name)
            result["LIMITS"] = freeze(limits)
        if "capabilities" in value:
            result.update(_capabilities(value["capabilities"], soc))
        if "dma" in value:
            raw_dma = value["dma"]
            if isinstance(raw_dma, Mapping) and raw_dma.get("encoding") == "fixed-channel":
                from tools.configure.domains.fixed_channel_dma import FixedChannelDmaPolicy
                result["FIXED_CHANNEL_DMA"] = FixedChannelDmaPolicy.from_validated(raw_dma)
            else:
                result["DMA_VECTOR"], result["DMA_TOPOLOGY"] = _dma(raw_dma)
                if "transfers" in raw_dma:
                    from tools.configure.providers.common import validate_dma_resource
                    routes = raw_dma["transfers"]
                    if not isinstance(routes, Mapping) or not routes:
                        fail("Selectable DMA requires a controller-to-request matrix")
                    validated = {}
                    for controller, directions in routes.items():
                        Symbol(controller)
                        _fields(directions, (), {"tx", "rx"})
                        if not directions:
                            fail("Selectable DMA transfer requires a direction")
                        for path in directions.values():
                            if not isinstance(path, str) or validate_dma_resource(
                                    "dma:" + path, result["DMA_TOPOLOGY"])[2] is None:
                                fail("Selectable DMA transfer requires a physical lane and request")
                        validated[controller] = MappingProxyType(dict(directions))
                    result["DMA_TRANSFERS"] = MappingProxyType(validated)
        shared = value.get("shared_irqs", {})
        if not isinstance(shared, Mapping):
            fail("Shared IRQ facts require a domain mapping")
        result["shared_irqs"] = MappingProxyType({
            name: _names(items, "shared IRQ resources") for name, items in shared.items()})
        if "clock" in value:
            raw_clock = value["clock"]
            if isinstance(raw_clock, Mapping) and raw_clock.get("model") == "fixed-profile":
                from tools.configure.clocks import FixedProfilePolicy
                result["clock"] = FixedProfilePolicy.from_validated(raw_clock)
            else:
                from tools.configure.domains.pll_mnpq import PllMnpqPolicy
                result["clock"] = use_policy(PllMnpqPolicy).from_validated(raw_clock)
        if "adc_group" in value:
            from tools.configure.policies.adc_group import AdcGroupPolicy
            result["ADC_GROUP"] = use_policy(AdcGroupPolicy).from_validated(
                value["adc_group"], bindings_document.get("hardware", {}))
        if "capture_audio" in value:
            from tools.configure.policies.capture_audio import CaptureAudioPolicy
            result["CAPTURE_AUDIO"] = use_policy(CaptureAudioPolicy).from_validated(value["capture_audio"], pinmux=pinmux)
        if "external_bus" in value:
            from tools.configure.policies.external_bus import ExternalBusPolicy
            result["EXTERNAL_BUS"] = use_policy(ExternalBusPolicy).from_validated(value["external_bus"], pinmux=pinmux)
        if "gpio_phase" in value:
            from tools.configure.policies.gpio_phase import GpioPhasePolicy
            result["GPIO_PHASE"] = use_policy(GpioPhasePolicy).from_validated(value["gpio_phase"])
        if "selection" in value:
            from tools.configure.policies.selection import SelectionPolicy
            result["SELECTION"] = SelectionPolicy.from_validated(value["selection"], pinmux=pinmux)
        if "dac_triggers" in value:
            from tools.configure import dac
            result["DAC_TRIGGERS"] = dac.trigger_facts(value["dac_triggers"])
        if "waveform" in value:
            from tools.configure.policies.timer_waveform import TimerWaveformPolicy
            result["WAVEFORM"] = use_policy(TimerWaveformPolicy).from_validated(value["waveform"], pinmux=pinmux)
        if "coupled_io" in value:
            from tools.configure.coupled_io import CoupledIoPolicy
            result["COUPLED_IO"] = CoupledIoPolicy.from_validated(value["coupled_io"], pinmux=pinmux)
        if "sai" in value:
            from tools.configure.policies.sai import SaiPolicy
            result["SAI"] = use_policy(SaiPolicy).from_validated(value["sai"], pinmux=pinmux)
        if "platform" in value:
            from tools.configure.generation.platform_bindings import PlatformBindings
            result["PLATFORM"] = PlatformBindings.from_validated(value["platform"])
        if "startup_memory" in value:
            from tools.configure.startup_memory import StartupMemoryPolicy
            result["EXTERNAL_MEMORY"] = StartupMemoryPolicy.from_validated(
                value["startup_memory"], external_bus=result.get("EXTERNAL_BUS"))
        if "packet" in value:
            from tools.configure.policies.packet import PacketPolicy
            result["PACKET"] = use_policy(PacketPolicy).from_validated(value["packet"], pinmux=pinmux)
        if "headers" in value:
            from tools.configure.generation.header_projection import HeaderProjection
            result["HEADER"] = HeaderProjection.from_validated(value["headers"])
        return cls(**result)

    def shares_irq(self, kind, key):
        return key in self.shared_irqs.get(kind, ())

    def binding_values(self, item, configuration=None):
        """Derive semantic scalars from the same admitted domain facts."""
        values = {}
        if item.kind == "can" and item.controller in self.CAN_CONTROLLERS:
            values["controller_index"] = self.CAN_CONTROLLERS.index(item.controller)
            if configuration is not None and configuration.can_domain is not None:
                values["has_filter_domain"] = True
                domain = configuration.can_domain
                values["can_split"] = domain.split
                values["can_filters"] = domain.filters
                values["can_filter_count"] = len(domain.filters)
                values["can_has_filters"] = bool(domain.filters)
                if domain.filters:
                    values["can_filters_present"] = True
        if item.kind in {"timer_capture", "advanced_pwm"}:
            binding = (self.TIMER_ADVANCED.binding(item.kind, item.controller)
                       if self.TIMER_ADVANCED is not None else None)
            pins = tuple((pin["pin"], pin["function"], pin.get("af")) for pin in item.pins)
            route = binding.route(pins) if binding is not None else None
            if route is None:
                fail("Selected timer has no admitted domain channel route")
            values["channel"] = route.channel
        if item.kind == "pwm":
            if configuration is None or len(item.pins) != 1:
                fail("Selected PWM channel requires its physical binding context")
            pin, = item.pins
            if isinstance(self.PINMUX_POLICY, FixedRoutePinMuxPolicy):
                channel = {"ch1": 1, "ch2": 2, "ch3": 3, "ch4": 4}.get(pin["function"])
            else:
                provider = configuration.provider_context.provider
                channel = provider.PWM_PIN_CHANNELS.get((item.controller, pin["pin"]))
            if channel is None:
                fail("Selected PWM route has no reviewed channel")
            values["channel"] = channel
        if item.kind == "exti" and self.GPIO_PHASE is not None:
            mask = self.GPIO_PHASE.exti_lines.get(item.controller)
            if mask is not None:
                values["exti_mask"] = mask
        elif item.kind == "exti" and configuration is not None and len(item.pins) == 1:
            pin, = item.pins
            if pin["function"] == "exti":
                pads = configuration.provider_context.provider.PAD_FACTS
                values["exti_mask"] = 1 << pads[pin["pin"]]["number"]
        if item.kind == "spi" and item.mode not in {"irq-frames", "multiline-poll"}:
            from tools.configure.spi_connections import binding_values
            values["spi"] = binding_values(item, configuration)
        for name in ("ADC_GROUP", "CAPTURE_AUDIO", "SAI", "WAVEFORM", "EXTERNAL_BUS", "PACKET", "COUPLED_IO"):
            policy = getattr(self, name)
            project = getattr(policy, "binding_values", None)
            if project is not None:
                result = project(item, configuration=configuration)
                if result is not None:
                    if not isinstance(result, Mapping):
                        fail("Private domain binding requires named immutable values")
                    for key, value in result.items():
                        Symbol(key)
                        if key in values:
                            fail("Private domain binding identity is duplicated: " + key)
                        values[key] = value
        return freeze(values)

    def execution_profile(self, item, children):
        """Select one finite layout from public semantics, never a predicate VM."""
        if item.kind == "uart":
            from tools.configure.uart_formats import execution_profile
            return execution_profile(item)
        if item.kind == "spi":
            return ("sequence" if item.interface_kind == "spi_dma_transaction"
                    else "default")
        if self.EXTERNAL_BUS is not None:
            return self.EXTERNAL_BUS.endpoint_profile(item, children)
        return "default"
