"""One selected I/O contract projection, without runtime device discovery.

SoC facts, exact routes and the actual provider mode gate establish support.
Validated typed options establish the selected public face. C limit expressions
remain expressions; unknown bounds never become unlimited hardware capacity.
These compiler records add no firmware objects unless an existing consumer emits
its explicitly selected readonly metadata.
"""
from collections.abc import Mapping
from dataclasses import dataclass, field, replace
from types import MappingProxyType

from tools.configure.providers import for_selection
from tools.configure.providers.common import CAN_FIXED_POLL_MODES, fail, mode_traits


ENDPOINT_DRIVERS = MappingProxyType({
    "spi-transaction": ("spi", "spi_transaction_device"),
    "spi-dma-transaction": ("spi", "spi_dma_transaction_device"),
})
FORMAT_KINDS = ("uart", "spi", "i2c", "adc", "can", "eth", "eth_frames")
FORMAT_FIELDS = MappingProxyType({
    "uart": ("data_bits", "parity", "stop_half_bits", "requested_baud"),
    "spi": ("word_bits", "configured_max_hz"),
    "i2c": ("address_bits", "configured_max_hz", "nominal_hz"),
    "adc": ("storage_bits", "signed_samples", "scan_channels"),
    "can": ("classic_payload_bytes", "hardware_tx_mailboxes"),
    "eth": ("vlan", "scatter_gather"),
    "eth_frames": ("vlan", "scatter_gather", "clock_domain"),
})


@dataclass(frozen=True)
class SupportContract:
    """Declared exact-part support; route presence is not selectability/HIL."""
    family: str
    part: str
    controller: str
    kind: str
    mode: str
    implementation: str
    reviewed_routes: tuple[str, ...]
    review_sources: tuple[str, ...]
    physical_qualified: bool = field(default=False, init=False)

    @property
    def reviewed_route_available(self):
        return bool(self.reviewed_routes)


@dataclass(frozen=True)
class SelectedContract:
    """Nominal public units and limits of one validated static identity.

    Limits are integers, existing C expressions, or None (not described).
    unit_bytes=None means no fixed byte width; typed units may be non-byte
    counts or per-request words, never a zero-sized payload. A
    descriptor, message and hardware segment retain distinct count bounds.
    """
    id: str
    provider: str
    controller: str
    kind: str
    mode: str
    public_class: str
    model: bool
    features: tuple[str, ...]
    unit: str = "not_applicable"
    unit_bytes: int | None = None
    buffer_alignment: int = 1
    max_transfer_units: int | str | None = None
    max_messages: int | str | None = None
    max_segment_units: int | str | None = None
    max_segments: int | str | None = None
    max_total_units: int | str | None = None
    word_bits: tuple[int, ...] = ()
    dma_engines: tuple[str, ...] = ()
    fields: Mapping = field(default_factory=dict)
    abort_scope: str = "not_applicable"
    continuity: str = "not_applicable"
    timestamp_source: str = "unknown"
    dma_policy: str = "none"
    cache_line_bytes: int = 0
    physical_qualified: bool = field(default=False, init=False)

    def __post_init__(self):
        object.__setattr__(self, "fields", MappingProxyType(dict(self.fields)))


@dataclass(frozen=True)
class SiliconPolicy:
    """Selected review expectation, never an observed silicon identity.

    Scope belongs to the selected provider's review and its stated constraints.
    This projection does not execute admission or observe a physical device.
    """
    part: str
    provider: str
    profile: str
    reviewed_revision_ids: tuple[int, ...]
    review_scope: str
    unknown_revision: str = field(default="reject", init=False)
    physical_qualified: bool = field(default=False, init=False)


def controller_class(item):
    """Physical controller and nominal public face have separate identities."""
    return ("pin_state" if item.kind == "gpio" and item.mode == "named-states" else
            "uart_word" if item.mode == "irq-words" else
            "spi_multiline" if item.kind == "spi" and item.mode == "multiline-poll" else
            "spi_frames" if item.kind == "spi" and item.mode == "irq-frames" else
            item.interface_kind or item.kind)


def endpoint_class(item):
    """Never substitute an enhanced endpoint for a legacy public type."""
    if item.driver in ENDPOINT_DRIVERS:
        return ENDPOINT_DRIVERS[item.driver][1]
    if item.kind == "external_bus":
        return item.driver.removesuffix("-endpoint")
    return ("usb_endpoint" if item.kind == "usb_device"
            else item.kind + "_device")


def _features(shape, model):
    features = ["MODEL"] if model else []
    if shape.polling:
        features.append("POLLING")
    if not model:
        for enabled, name in ((shape.irq, "IRQ"), (shape.tx_dma, "TX_DMA"),
                              (shape.rx_dma, "RX_DMA"),
                              (shape.bus_master, "BUS_MASTER_DMA")):
            if enabled:
                features.append(name)
    if shape.block_stream:
        features.append("BLOCK_STREAM")
        if shape.dma and not shape.continuous:
            features.append("STREAM_GAPS")
    return tuple(features)


def _format(item, provider, shape):
    kind, options = item.kind, item.options
    fields = {}
    abort = "request" if shape.irq and kind != "adc" else "not_applicable"
    continuity, source = "not_applicable", "unknown"
    formats = getattr(provider, "PUBLIC_FORMATS", ())
    if kind in FORMAT_KINDS and kind not in formats and f"{kind}:{item.mode}" not in formats:
        fail("I/O traits require an explicit provider format review")
    if kind == "uart":
        frame = options.frame
        fields = dict(data_bits=frame.data_bits if frame else 8,
                      parity=({"none": 0, "even": 1, "odd": 2}[frame.parity]
                              if frame else 0),
                      stop_half_bits=frame.stop_bits * 2 if frame else 2,
                      requested_baud=options.baud)
        if options.wire is not None and options.wire.protocol == "smartcard":
            fields.update(parity=1, stop_half_bits=3)
        continuity = ("model" if provider.MODEL else "double_buffer"
                      if shape.continuous else "rearm_gap"
                      if shape.rx_dma else "not_applicable"
                      if shape.polling else "irq_buffered")
        if shape.polling:
            abort = "request"
        if not provider.MODEL and options.rx_profile == "events":
            source = "irq_observation"
    elif kind == "spi":
        fields = dict(word_bits=0 if controller_class(item) ==
                      "spi_dma_transaction" else
                      options.frames.word_bits if options.frames else 8,
                      configured_max_hz=options.max_hz)
    elif kind == "i2c":
        # Zero identifies endpoint-owned widths on a mixed-width controller.
        fields = dict(address_bits=0 if provider.ENDPOINT_POLICY.i2c_ten_bit
                      and not (shape.write_only or shape.read_only) else 7,
                      configured_max_hz=options.max_hz, nominal_hz=0)
    elif kind == "adc":
        fields = dict(storage_bits=16, signed_samples=0,
                      scan_channels=len(options.channels))
        if shape.block_stream:
            continuity = "double_buffer" if shape.continuous else "rearm_gap"
            source = "irq_observation"
    elif kind == "adc_group" and shape.continuous:
        abort = "controller_pending"
        continuity = "double_buffer"
        source = "service_observation"
    elif kind == "capture" and item.mode == "jpeg-blocks":
        abort = "controller_pending"
        continuity = "double_buffer"
        source = "service_observation"
    elif kind == "capture" and item.mode in {"frames-raw", "frames-jpeg"}:
        abort = "controller_pending"
        continuity = "rearm_gap"
        source = "service_observation"
    elif kind == "can":
        mailboxes = getattr(provider, "CLASSIC_CAN_MAILBOXES", None)
        if type(mailboxes) is not int or mailboxes <= 0:
            fail("CAN traits require a reviewed physical mailbox topology")
        exposed = 1 if item.mode in CAN_FIXED_POLL_MODES else mailboxes
        fields = dict(classic_payload_bytes=8, hardware_tx_mailboxes=exposed)
        abort = "request"
        source = ("service_observation" if item.mode in CAN_FIXED_POLL_MODES
                  else "irq_observation")
    elif kind in {"eth", "eth_frames"}:
        from tools.configure.ethernet import (
            enhanced_frames, hardware_timestamps, tx_fragments)

        fields = dict(vlan=int(kind == "eth_frames"), scatter_gather=0)
        if kind == "eth_frames":
            fields["scatter_gather"] = int(
                enhanced_frames(kind, item.mode) or
                tx_fragments(item.mode, options.tx_count) > 1)
            fields["clock_domain"] = options.clock_domain
        abort = "controller_pending"
        source = ("hardware_event" if hardware_timestamps(kind, item.mode)
                  else "acquire_observation")
    if shape.staged_block_units and not provider.MODEL:
        continuity = "circular_staging"
    dma = not provider.MODEL and (shape.dma or shape.bus_master)
    line = provider.CPU_FEATURES["dcache_line_bytes"] if dma else 0
    policy = "none"
    if dma:
        policy = "domain_cache_line" if line else "provider_domain"
    result = dict(fields=fields, abort_scope=abort, continuity=continuity,
                  timestamp_source=source, dma_policy=policy,
                  cache_line_bytes=line)
    selected_format = getattr(provider, "selected_format", None)
    if selected_format is not None:
        result.update(selected_format(item, shape))
    return result


def describe(item, endpoint=None, *, public_class=None):
    """Project a validated controller/child after its actual mode gate.

    A synthetic ControllerIR can exercise individual projections in tests; it
    does not establish a reviewed physical route or replace full resolution.
    """
    provider = for_selection(item)
    provider.mode_implementation(item.kind, item.mode, item.controller)
    shape = mode_traits(item.kind, item.mode)
    audio_policy = getattr(provider, "CAPTURE_AUDIO", None) if item.kind == "audio" else None
    if item.mode == "master-rx-blocks" and getattr(audio_policy, "staged_block_frames", 0):
        shape = replace(shape, block_stream=True)
    if item.mode == "master-tx-blocks":
        tx_frames = getattr(audio_policy, "transmit_block_frames", 0)
        if tx_frames:
            shape = replace(shape, block_stream=True, staged_block_units=tx_frames)
    selected = (endpoint_class(endpoint) if endpoint is not None else
                controller_class(item))
    if public_class is not None and public_class != selected:
        if not (public_class == "mdio" and item.kind in {"eth", "eth_frames"} and
                endpoint is None):
            fail("Capability class differs from the selected public face")
        selected = public_class
    if endpoint is not None and (endpoint.controller != item.id or
                                 endpoint.kind != item.kind):
        fail("Selected endpoint differs from its actual controller")
    kind = item.kind
    nominal_kind, nominal_mode = kind, item.mode
    target_direction = None
    if kind == "external_bus" and endpoint is not None:
        nominal_kind = selected
        nominal_mode = ("8080-16" if selected=="parallel16" else endpoint.options.mode)
        shape = mode_traits(nominal_kind, nominal_mode)
    limits = {}
    if kind == "rtc":
        if item.mode == "backup-adopt-counter":
            limits.update(unit="ticks", unit_bytes=4, buffer_alignment=4,
                          max_transfer_units=1, word_bits=(32,))
        elif item.mode in {"backup-adopt", "backup-provision"}:
            limits.update(unit="words", unit_bytes=2, buffer_alignment=4,
                          max_transfer_units=1, word_bits=(16,))
        else:
            limits.update(unit="occurrences", max_transfer_units=1)
    elif kind == "lptim":
        limits.update(unit="ticks", max_transfer_units=65536)
    elif kind == "audio" and shape.staged_block_units:
        limits.update(unit="frames", unit_bytes=2 * item.options.slot_bits // 8,
                      buffer_alignment=2, word_bits=(item.options.sample_bits,))
    elif kind == "block":
        if item.options.protocol == "sdio":
            if item.mode in {"sdio-cmd53-read-dma-irq", "sdio-cmd53-read-dma-poll"}:
                limits.update(unit="bytes", unit_bytes=1, buffer_alignment=4,
                              max_transfer_units=512)
            elif item.mode == "sdio-cmd53-read-poll":
                maximum = item.options.max_blocks * 512
                if item.integration is not None:
                    ram = max((region.size for region in item.integration.memory_regions),
                              default=maximum)
                    maximum = min(maximum, ram)
                limits.update(unit="bytes", unit_bytes=1, buffer_alignment=4,
                              max_transfer_units=maximum)
            elif item.mode == "sdio-cmd53-write-poll":
                limits.update(unit="bytes", unit_bytes=1, buffer_alignment=4,
                              max_transfer_units=32)
            elif item.mode != "sdio-cmd52-poll":
                limits.update(unit="bytes", unit_bytes=1,
                              buffer_alignment=16 if item.mode == "sdio-dma" else 4,
                              max_transfer_units=item.options.max_blocks * 2048)
        else:
            limits.update(unit="blocks", unit_bytes=512,
                          buffer_alignment=16 if item.mode == "sdio-dma" else 4,
                          max_transfer_units=item.options.max_blocks)
    elif kind == "external_bus" and endpoint is not None:
        if selected == "parallel16":
            limits.update(unit="words", unit_bytes=2, buffer_alignment=2,
                          max_transfer_units=76800, word_bits=(16,))
        else:
            limits.update(unit="bytes", unit_bytes=1,
                          max_transfer_units=(endpoint.options.bytes
                              if endpoint.options.mode in {"cpu-window","psram-window"} else None))
    if kind in {"uart", "spi", "i2c", "i2c_target", "can", "can_fd", "eth", "eth_frames",
                "usb_device", "usb_host"}:
        limits.update(unit="bytes", unit_bytes=1, word_bits=(8,))
    if (kind == "uart" and item.options.wire is not None and
            item.options.wire.protocol == "smartcard"):
        limits["max_transfer_units"] = 1
    if kind == "entropy":
        limits.update(unit="words", unit_bytes=4, buffer_alignment=4,
                      max_transfer_units=1, word_bits=(32,))
    if kind == "crc":
        limits.update(unit="words", unit_bytes=4, buffer_alignment=4,
                      word_bits=(32,))
    if kind in {"uart", "spi"} and shape.dma:
        limits["max_transfer_units"] = "UINT16_MAX"
    if kind == "spi" and item.mode == "irq-frames":
        width = item.options.frames.word_bits // 8
        limits.update(unit="words", unit_bytes=width, buffer_alignment=width,
                      max_transfer_units="UINT16_MAX",
                      word_bits=(item.options.frames.word_bits,))
    elif kind == "spi" and item.mode == "multiline-poll":
        limits.update(max_transfer_units=256, max_segments="NX_SPI_MAX_SEGMENTS",
                      max_segment_units=256, max_total_units=256)
    elif kind == "spi" and not shape.dma and not provider.MODEL:
        limits["max_transfer_units"] = 256
    elif kind == "i2c" and not provider.MODEL:
        limits["max_transfer_units"] = "NX_I2C_BOUNDED_MAX_MESSAGE_BYTES"
        limits["max_messages"] = (
            1 if shape.dma and (shape.write_only or shape.read_only)
            else "NX_I2C_BOUNDED_MAX_MESSAGES")
    elif kind == "i2c_target":
        binding = provider.binding(kind, item.mode, item.controller)
        if item.mode == "target-tx-irq":
            target_direction = "transmit_only"
        elif item.mode == "target-rx-irq" or binding.i2c_target_receive_only:
            target_direction = "receive_only"
        elif item.mode == "target-write-read-irq":
            target_direction = "write_read_only"
        spans = 1 if target_direction in {"receive_only", "transmit_only"} else 2
        limits.update(max_transfer_units=256 * spans, max_segment_units=256,
                      max_segments=spans, max_total_units=256 * spans)
    elif kind == "pwm_adc" and item.mode in {
            "injected-control", "injected-power-stage"}:
        limits.update(unit="cycles", unit_bytes=None, buffer_alignment=2,
                      max_transfer_units=None, word_bits=(12,))
    elif kind in {"adc", "pwm_adc"}:
        count = len(item.options.channels)
        bound = (1 if item.mode == "finite-injected" else
                 "UINT16_MAX" if kind == "pwm_adc" else
                 f"UINT16_MAX - UINT16_MAX % {count}U" if shape.block_stream else count)
        limits.update(unit="samples", unit_bytes=2, buffer_alignment=2,
                      max_transfer_units=bound)
    elif kind == "adc_group":
        width = (2 if item.mode == "injected-sequence" or
                 item.options.operation == "triple-simultaneous" or
                 item.options.sample_stride == 1 else 4)
        limits.update(unit="frames", unit_bytes=item.options.scan_stride,
                      buffer_alignment=width,
                      max_transfer_units=item.options.max_frames,
                      word_bits=(item.options.resolution_bits,))
    elif kind == "capture" and item.mode == "jpeg-blocks":
        limits.update(unit="words", unit_bytes=4, buffer_alignment=4,
                      max_transfer_units=65535, word_bits=(32,))
    elif kind == "capture" and item.mode in {"frames-raw", "frames-jpeg"}:
        limits.update(unit="frames", buffer_alignment=4)
    elif kind in {"can", "can_fd"}:
        limits.update(max_transfer_units=64 if kind == "can_fd" else 8,
                      max_messages=1)
    elif kind == "eth":
        limits.update(max_transfer_units="NX_ETH_FRAME_MAX",
                      buffer_alignment=4, max_messages=1)
    elif kind == "eth_frames":
        from tools.configure.ethernet import tx_fragments

        limits.update(max_transfer_units="NX_ETH_FRAME_MAX + 4U",
                      buffer_alignment=4,
                      max_segments=tx_fragments(item.mode, item.options.tx_count),
                      max_messages=1)
    elif kind == "usb_device":
        limits.update(max_transfer_units=endpoint.options.max_packet
                      if endpoint is not None else
                      1024 if item.mode in {"device-hs-ulpi", "otg-hs-ulpi"} else 64,
                      max_messages=1)
    elif kind == "usb_host":
        limits.update(max_transfer_units=1024 if item.mode == "host-hs-ulpi"
                      else 1023, buffer_alignment=4 if item.options.engine == "dma" else 1,
                      max_messages=1)
    elif kind == "flash":
        unit = (1 if provider.MODEL else
                getattr(provider, "FLASH_PROGRAM_UNIT", None))
        alignment = (1 if provider.MODEL else
                     getattr(provider, "FLASH_INPUT_ALIGNMENT", None))
        if any(type(value) is not int or not 1 <= value <= 65535 or
               value & (value - 1) for value in (unit, alignment)):
            fail("Flash provider requires exact power-of-two units/alignment")
        limits.update(unit="program_units", unit_bytes=unit,
                      buffer_alignment=alignment)
    if shape.staged_block_units:
        limits["max_transfer_units"] = shape.staged_block_units
    selected_limits = getattr(provider, "selected_limits", None)
    if selected_limits is not None:
        limits.update(selected_limits(item, shape))
    formatted = _format(item, provider, shape)
    if target_direction is not None:
        formatted["fields"] = {**formatted["fields"], target_direction: 1}
    if kind == "i2c":
        if shape.write_only:
            formatted["fields"]["write_only"] = 1
        if shape.read_only:
            formatted["fields"]["read_only"] = 1
        if endpoint is not None:
            formatted["fields"]["address_bits"] = endpoint.options.address_bits
    if kind == "external_bus" and selected == "memory_window":
        formatted["fields"] = dict(
            window_address=endpoint.options.address,
            window_bytes=endpoint.options.bytes,
            startup_backing=endpoint.options.mode == "startup-memory")
    if endpoint is not None and kind == "spi":
        formatted["fields"] = {
            **formatted["fields"],
            "configured_max_hz": endpoint.options.max_hz}
    if selected == "uart_word":
        limits.update(unit="words", unit_bytes=2, buffer_alignment=2,
                      max_transfer_units=None, word_bits=(9,))
    elif selected in {"spi_transaction_device", "spi_dma_transaction",
                      "spi_dma_transaction_device"}:
        policy = provider.ENDPOINT_POLICY
        if not (policy.spi_transaction if selected == "spi_transaction_device"
                else policy.spi_dma is not None):
            fail("SPI transaction traits require an explicitly reviewed "
                 "provider")
        dma = selected != "spi_transaction_device"
        if dma != (shape.dma or item.mode == "async-model"):
            fail("SPI transaction traits differ from the selected "
                 "provider mode")
        bits = ((8,) if endpoint is not None and
                endpoint.options.model_bytes is not None else (8, 16))
        bound = "UINT16_MAX" if dma else None if provider.MODEL else 256
        limits.update(unit="words", unit_bytes=None, word_bits=bits,
                      max_transfer_units=None if dma else bound,
                      max_segments="NX_SPI_MAX_SEGMENTS",
                      max_segment_units=bound,
                      max_total_units="NX_SPI_MAX_SEGMENTS * UINT16_MAX"
                      if dma else bound)
        formatted["fields"] = {
            **formatted["fields"], "word_bits": 0 if len(bits) > 1 else bits[0]}
    elif selected == "mdio":
        limits.update(unit="registers", unit_bytes=2, max_transfer_units=1,
                      buffer_alignment=1, max_messages=1, word_bits=(16,))
        formatted = dict(fields={}, abort_scope="not_applicable",
                         continuity="not_applicable",
                         timestamp_source="unknown",
                         dma_policy="none", cache_line_bytes=0)
    engines = tuple(sorted({path.split(":", 1)[0]
                            for path in item.dma}))
    return SelectedContract(
        id=endpoint.id if endpoint is not None else item.id,
        provider=item.provider, controller=item.controller, kind=nominal_kind,
        mode=nominal_mode, public_class=selected, model=provider.MODEL,
        features=("POLLING",) if selected == "mdio" else
        _features(shape, provider.MODEL), dma_engines=engines,
        **formatted, **limits)


def for_configuration(result):
    """Return selected nominal contracts, never a maximum device pool."""
    records = [describe(item) for item in result.controllers]
    controllers = {item.id: item for item in result.controllers}
    records += [describe(controllers[item.controller], item)
                for item in result.devices]
    records += [describe(item, public_class="mdio") for item in
                result.controllers if item.kind in {"eth", "eth_frames"}]
    return tuple(records)


def _silicon_policy(result, item=None):
    """Read one existing selected admission, without widening its scope."""
    if item is not None:
        if item not in result.controllers or item.provider != result.soc_family:
            fail("Selected silicon profile belongs to no ADC group owner")
    provider = for_selection(result)
    selected_policy = getattr(provider, "silicon_policy", None)
    policy = (selected_policy(result, item)
              if selected_policy is not None else None)
    if (item is None and result.clock_plan is not None and
            result.clock_plan.reviewed_revision_ids and policy is None):
        fail("Selected silicon clock review has no maintained provider")
    return policy


def silicon_policy(result, item=None):
    """Project one selected rule; absent system review never grants admission."""
    policy = _silicon_policy(result, item)
    if item is not None and policy is None:
        fail("Selected silicon profile belongs to no ADC group owner")
    return policy


def silicon_policies(result):
    """Keep existing system and controller rules under their actual owners.

    None entries mean no completed review in this projection, never approval
    of an unknown revision. Endpoints do not acquire a controller's admission.
    """
    policies = {None: _silicon_policy(result)}
    policies.update((item.id, _silicon_policy(result, item))
                    for item in result.controllers)
    return MappingProxyType(policies)


def capability(item, model, endpoint=None, *, public_class=None):
    """Adapt the selected contract to the existing optional C capability ABI."""
    record = describe(item, endpoint, public_class=public_class)
    if type(model) is not bool or model != record.model:
        fail("Capability model flag differs from the selected provider")
    flags = " | ".join("NX_IO_CAP_" + name for name in record.features)
    # The existing broad C field holds segment count for enhanced SPI only;
    # the canonical contract keeps messages and segments dimensionally apart.
    messages = (record.max_segments if record.public_class in {
        "spi_transaction_device", "spi_dma_transaction",
        "spi_dma_transaction_device"} else record.max_messages)
    return (flags or "0U", record.max_transfer_units or 0,
            record.unit_bytes or 0, record.buffer_alignment,
            messages or 0)
