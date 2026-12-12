"""Pure reviewed parallel-capture and I2S prescaler planning.

The selected package owns pad routes, DMA requests and electrical/clock limits.
This module validates semantic signal roles and calculates exact quantities; it
has no vendor imports, C output, register encodings or MCU-name selection.
"""
from collections.abc import Mapping
from dataclasses import dataclass
from fractions import Fraction
from math import ceil

from tools.configure.dependencies import policy_digest
from tools.configure.generation.calls import Symbol
from tools.configure.media_schema import CROP_FIELDS, STANDARDS
from tools.configure.providers.common import fail, integer, route_dma
from tools.configure.records import freeze
from tools.configure.pinmux import NumericPinMuxPolicy

POLICY_SHA256 = policy_digest()

CAPTURE_MODES = ("snapshot-raw", "snapshot-jpeg", "raw-blocks", "jpeg-blocks",
                 "frames-raw", "frames-jpeg")
AUDIO_MODES = tuple(role + "-" + direction + suffix
                    for suffix in ("", "-blocks")
                    for role in ("master", "slave")
                    for direction in ("tx", "rx", "duplex"))
CAPTURE_FIELDS = frozenset(("pixel_clock_hz", "poll_limit", "frame_divisor",
    "pclk_falling", "hsync_high", "vsync_high", "codes", "crop",
    "max_service_gap_us", "irq_priority", "calls_os"))
AUDIO_FIELDS = frozenset(("standard", "sample_bits", "slot_bits", "mclk",
    "cpol_high", "poll_limit", "sample_rate_hz", "pll_n", "pll_r",
    "max_error_ppm", "max_sample_rate_hz", "max_service_gap_us",
    "irq_priority", "calls_os"))


def _fields(value, fields):
    if not isinstance(value, Mapping) or set(value) != set(fields):
        fail("Capture/audio mechanism requires exact named facts")


def _numbers(values, name):
    if not isinstance(values, (list, tuple)) or not values or len(set(values)) != len(values):
        fail("Capture/audio " + name + " requires explicit distinct values")
    return tuple(integer(item, 1, context=name) for item in values)


def _alternates(values, pinmux, context):
    if (not isinstance(values, (list, tuple)) or not values or
            len(set(values)) != len(values)):
        fail(context + " requires distinct explicit selectors")
    return tuple(pinmux.validate(value, context) for value in values)


def _bounds(values, name):
    numbers = _numbers(values, name)
    if len(numbers) != 2 or numbers[0] >= numbers[1]:
        fail("Capture/audio " + name + " requires increasing bounds")
    return numbers


def boolean(value, name):
    if type(value) is not bool:
        fail(name + " must be boolean")


@dataclass(frozen=True)
class SystemClockI2sPolicy:
    """Stereo I2S over a reviewed direct system clock and pad route."""

    controllers: tuple[str, ...]
    source: str
    nominal_hz: int
    source_hz_range: tuple[int, int]
    sample_rates: tuple[int, int]
    prescaler: tuple[int, int]
    format: Mapping
    receiver: Mapping | None
    transmit_block_frames: int

    @classmethod
    def from_validated(cls, value):
        fields = {"mechanism", "controllers", "source", "nominal_hz",
                  "source_hz_range", "sample_rate_hz", "prescaler", "format"}
        if "receiver" in value:
            fields.add("receiver")
        if "transmit_block_frames" in value:
            fields.add("transmit_block_frames")
        _fields(value, fields)
        controllers = value["controllers"]
        if (not isinstance(controllers, (tuple, list)) or not controllers
                or any(type(controller) is not str for controller in controllers)
                or len(set(controllers)) != len(controllers)):
            fail("System-clock I2S requires distinct controller identities")
        for controller in controllers:
            Symbol(controller)
        source = value["source"]
        if type(source) is not str or not source:
            fail("System-clock I2S requires a named direct source")
        nominal = integer(value["nominal_hz"], 1, context="I2S SYSCLK Hz")
        source_range = _bounds(value["source_hz_range"], "I2S SYSCLK range")
        if not source_range[0] <= nominal <= source_range[1]:
            fail("I2S nominal SYSCLK must be inside the source range")
        sample_rates = _bounds(value["sample_rate_hz"], "I2S sample rate")
        prescaler = _bounds(value["prescaler"], "I2S prescaler")
        if prescaler[0] < 4 or prescaler[1] > 511:
            fail("System-clock I2S divider must use 2×I2SDIV + ODD in [4,511]")
        receiver = value.get("receiver")
        if "receiver" in value:
            fields = {"prescaler", "format"}
            if isinstance(receiver, Mapping) and "staged_block_frames" in receiver:
                fields.add("staged_block_frames")
            _fields(receiver, fields)
            integer(receiver["prescaler"], *prescaler, "I2S receive prescaler")
            cls._wire_format(receiver["format"])
            if "staged_block_frames" in receiver:
                integer(receiver["staged_block_frames"], 1, 32767,
                        "I2S staged block frames")
        tx_frames = (integer(value["transmit_block_frames"], 2, 32767,
                             "I2S staged transmit block frames")
                     if "transmit_block_frames" in value else 0)
        return cls(tuple(controllers), source, nominal, source_range, sample_rates,
                   prescaler, cls._wire_format(value["format"]), freeze(receiver),
                   tx_frames)

    @property
    def staged_block_frames(self):
        return 0 if self.receiver is None else self.receiver.get("staged_block_frames", 0)

    @staticmethod
    def _wire_format(wire):
        _fields(wire, {"standard", "sample_bits", "slot_bits", "cpol_high"})
        if (wire["standard"] not in ("philips", "msb", "lsb")
                or type(wire["sample_bits"]) is not int
                or wire["sample_bits"] not in (16, 24, 32)
                or type(wire["slot_bits"]) is not int
                or wire["slot_bits"] not in (16, 32)
                or wire["sample_bits"] > wire["slot_bits"]):
            fail("System-clock I2S requires a reviewed stereo word format")
        boolean(wire["cpol_high"], "I2S clock polarity")
        return freeze(wire)

    def validate(self, selection, route):
        mode = selection["mode"]
        receive = mode in {"master-rx", "master-rx-blocks"}
        staged = mode in {"master-rx-blocks", "master-tx-blocks"}
        if (route["kind"] != "audio" or route["controller"] not in self.controllers
                or (mode not in {"master-tx", "master-tx-blocks"}
                    and (not receive or self.receiver is None))
                or (mode == "master-rx-blocks" and not self.staged_block_frames)
                or (mode == "master-tx-blocks" and not self.transmit_block_frames)):
            fail("System-clock I2S requires a reviewed master route")
        wire = self.receiver["format"] if receive else self.format
        for field, value in wire.items():
            chosen = selection.get(field)
            if type(chosen) is not type(value) or chosen != value:
                fail("System-clock I2S requires the reviewed " + field)
        if selection.get("mclk") is not False or selection.get("calls_os", False):
            fail("System-clock I2S uses no MCLK or OS interrupt calls")
        if {"pll_n", "pll_r"} & selection.keys():
            fail("System-clock I2S has no auxiliary PLL")
        if staged:
            integer(selection.get("max_sample_rate_hz"), 1, self.sample_rates[1],
                    "I2S maximum sample rate")
            integer(selection.get("max_service_gap_us"), 1, 1000000,
                    "I2S maximum service gap")
        elif {"max_sample_rate_hz", "max_service_gap_us"} & selection.keys():
            fail("System-clock I2S service and sample rate bounds require staged blocks")
        budget = selection.get("poll_limit", 1)
        if type(budget) is not int or budget != 1:
            fail("System-clock I2S performs one bounded drain observation per service")
        integer(selection.get("sample_rate_hz"), *self.sample_rates,
                "I2S requested sample rate")
        integer(selection.get("max_error_ppm"), 0, 100000, "I2S max error ppm")
        if tuple(pin["function"] for pin in route["pins"]) != ("ws", "ck", "sd"):
            fail("System-clock I2S requires exactly WS, CK and SD")

    def resolve_fields(self, selection, route, clock, clock_plan):
        if (clock_plan is None or clock_plan.get("parameters") is not None
                or clock["source"] != self.source
                or clock["input_hz"] != self.nominal_hz
                or clock["core_hz"] != self.nominal_hz):
            fail("I2S requires the reviewed direct SYSCLK profile")
        target = selection["sample_rate_hz"]
        mode = selection["mode"]
        receive = mode in {"master-rx", "master-rx-blocks"}
        wire = self.receiver["format"] if receive else self.format
        frame_bits = 2 * wire["slot_bits"]
        slowest_clock, fastest_clock = self.source_hz_range
        minimum_rate, maximum_rate = self.sample_rates
        # Quantize only among divisors that keep the wire rate in range.
        low = max(self.prescaler[0],
                  ceil(Fraction(fastest_clock, frame_bits * maximum_rate)))
        high = min(self.prescaler[1], slowest_clock // (frame_bits * minimum_rate))
        if low > high:
            fail("I2S no divider fits the electrical sample rate range")
        base = Fraction(self.nominal_hz, frame_bits)
        if receive:
            divider = self.receiver["prescaler"]
            if not low <= divider <= high:
                fail("I2S receive divider falls outside the electrical sample rate range")
        else:
            floor = base // target
            neighbours = {max(low, min(high, item)) for item in (floor, floor + 1)}
            divider = min(neighbours, key=lambda item: (abs(base / item - target), item))
        actual = base / divider
        if abs(actual - target) * 1000000 > target * selection["max_error_ppm"]:
            fail("I2S actual sample rate exceeds the explicit ppm bound")
        fields = dict(pll_n=0, pll_r=0, pll_input_hz=0, pll_m=0, pll_hse=False,
                      divider=divider // 2, odd=bool(divider & 1), poll_limit=1,
                      rate_numerator=actual.numerator, rate_denominator=actual.denominator)
        if mode in {"master-rx-blocks", "master-tx-blocks"}:
            max_rate = selection["max_sample_rate_hz"]
            gap = selection["max_service_gap_us"]
            if Fraction(fastest_clock, frame_bits * divider) > max_rate:
                fail("I2S fastest sample rate exceeds the staged bound")
            # Leave one gap each for observation and copying, plus timer
            # quantization. TX allows one extra frame for the HW pipeline.
            available_frames = (self.staged_block_frames if receive
                                else self.transmit_block_frames - 1)
            if (2 * gap + 2) * max_rate >= available_frames * 1000000:
                fail("I2S maximum service gap is too long for the staged block at the bounded sample rate")
            fields.update(continuous=True, max_sample_rate_hz=max_rate,
                          max_service_gap_us=gap)
        return fields

    def dma_paths(self, route, mode):
        paths = tuple(route_dma(route, mode))
        if len(paths) != 1:
            fail("System-clock I2S requires one wired DMA lane")
        return paths


@dataclass(frozen=True)
class CaptureAudioPolicy:
    capture: Mapping
    audio: Mapping

    @classmethod
    def from_validated(cls, value, *, pinmux):
        if isinstance(value, Mapping) and value.get("mechanism") == "i2s-system-clock-v1":
            return SystemClockI2sPolicy.from_validated(value)
        if not isinstance(pinmux, NumericPinMuxPolicy):
            fail("Capture/audio requires its selected numeric pinmux policy")
        capture_only = isinstance(value, Mapping) and value.get("mechanism") == "parallel-capture-v1"
        _fields(value, {"mechanism", "capture"} if capture_only else {"mechanism", "capture", "audio"})
        if not capture_only and value["mechanism"] != "capture-i2s-v1":
            fail("Capture/audio mechanism is not reviewed")
        capture, audio = value["capture"], value.get("audio")
        _fields(capture, {"controllers", "alternates", "widths", "embedded_widths",
            "jpeg_widths", "pixel_clock_max_hz", "pixel_core_ratio",
            "frame_divisors", "crop_limits"})
        if (not isinstance(capture["controllers"], (list, tuple)) or
                not capture["controllers"] or
                len(set(capture["controllers"])) != len(capture["controllers"])):
            fail("Capture controller identities must be explicit and distinct")
        for name in capture["controllers"]:
            Symbol(name)
        for name in ("widths", "embedded_widths", "jpeg_widths", "frame_divisors"):
            _numbers(capture[name], "Capture " + name)
        _alternates(capture["alternates"], pinmux, "Capture alternate selector")
        if (not set(capture["embedded_widths"]) <= set(capture["widths"]) or
                not set(capture["jpeg_widths"]) <= set(capture["widths"])):
            fail("Capture specialized widths exceed the reviewed parallel port")
        integer(capture["pixel_clock_max_hz"], 1, context="Capture pixel clock")
        _bounds(capture["pixel_core_ratio"], "Capture pixel/core ratio")
        _fields(capture["crop_limits"], CROP_FIELDS)
        for item in capture["crop_limits"].values():
            integer(item, 1, context="Capture crop bound")
        if capture_only:
            return cls(freeze(capture), freeze({"clock_groups": {}}))
        _fields(audio, {"controllers", "sample_bits", "slot_bits", "sample_rate_hz",
            "pll_n", "pll_r", "pll_input_hz", "pll_vco_hz", "pll_output_max_hz",
            "prescaler", "mclk_channel_factor", "external_sources", "clock_groups"})
        if not isinstance(audio["controllers"], Mapping) or not audio["controllers"]:
            fail("I2S requires explicit controller/signal facts")
        for name, roles in audio["controllers"].items():
            Symbol(name)
            _fields(roles, {"ws", "ck", "sd", "ext_sd", "mclk"})
            for alternates in roles.values():
                _alternates(alternates, pinmux, "I2S alternate selector")
        for name in ("sample_bits", "slot_bits"):
            _numbers(audio[name], "I2S " + name)
        for name in ("sample_rate_hz", "pll_n", "pll_r", "pll_input_hz", "pll_vco_hz", "prescaler"):
            _bounds(audio[name], "I2S " + name)
        for name in ("pll_output_max_hz", "mclk_channel_factor"):
            integer(audio[name], 1, context="I2S " + name)
        sources = audio["external_sources"]
        if (not isinstance(sources, (list, tuple)) or not sources or
                any(not isinstance(source, str) or not source for source in sources) or
                len(set(sources)) != len(sources)):
            fail("I2S external PLL sources require distinct named facts")
        groups = audio["clock_groups"]
        if not isinstance(groups, Mapping) or not groups:
            fail("I2S requires explicit shared clock groups")
        members = []
        for name, owners in groups.items():
            Symbol(name)
            if (not isinstance(owners, (list, tuple)) or not owners or
                    any(owner not in audio["controllers"] for owner in owners)):
                fail("I2S clock group requires reviewed controller identities")
            members.extend(owners)
        if len(set(members)) != len(members) or set(members) != set(audio["controllers"]):
            fail("I2S each controller requires one explicit shared clock group")
        return cls(freeze(capture), freeze(audio))

    def validate_controller_set(self, selected):
        """One shared auxiliary clock cannot serve incompatible master plans."""
        for owners in self.audio["clock_groups"].values():
            plans = {(item["pll_n"], item["pll_r"]) for item in selected
                     if item["kind"] == "audio" and item["controller"] in owners
                     and item["mode"].startswith("master-")}
            if len(plans) > 1:
                fail("Selected I2S masters require compatible shared clock tuples")

    def _capture_geometry(self, route):
        if route["controller"] not in self.capture["controllers"]:
            fail("Capture requires a reviewed parallel controller")
        functions = tuple(pin["function"] for pin in route["pins"])
        embedded = "hsync" not in functions and "vsync" not in functions
        prefix = ("pclk",) if embedded else ("pclk", "hsync", "vsync")
        bits = len(functions) - len(prefix)
        expected = prefix + tuple("d" + str(index) for index in range(bits))
        if (functions != expected or bits not in self.capture["widths"] or
                any(pin["af"] not in self.capture["alternates"]
                    for pin in route["pins"])):
            fail("Capture route differs from reviewed parallel signal roles/width")
        if embedded and bits not in self.capture["embedded_widths"]:
            fail("Embedded synchronization exceeds the reviewed capture width")
        return bits, embedded

    def validate(self, selection, route):
        kind, mode = route["kind"], selection["mode"]
        if kind not in {"capture", "audio"}:
            fail("Capture/audio policy has no selected public domain")
        modes = CAPTURE_MODES if kind == "capture" else AUDIO_MODES
        if mode not in modes:
            fail("Capture/audio mode is not reviewed")
        fields = CAPTURE_FIELDS if kind == "capture" else AUDIO_FIELDS
        required = (fields - {"codes", "crop", "max_service_gap_us", "calls_os"}
                    if kind == "capture" else fields - {
                        "sample_rate_hz", "pll_n", "pll_r", "max_error_ppm", "calls_os",
                        "max_sample_rate_hz", "max_service_gap_us"})
        if required - selection.keys():
            fail(kind + " requires explicit " + ", ".join(sorted(required - selection.keys())))
        integer(selection["poll_limit"], 1, 10000000, kind + " poll_limit")
        if selection.get("calls_os", False):
            fail(kind + " IRQs only latch hardware; calls_os must be false")
        if not self.audio.get("controllers") and (
                kind != "capture" or mode not in CAPTURE_MODES or
                any(name in selection for name in ("crop", "codes"))):
            fail("Parallel capture requires external synchronization and an uncropped transfer")
        if kind == "capture":
            self._validate_capture(selection, route)
        else:
            self._validate_audio(selection, route)

    def _validate_capture(self, selection, route):
        mode = selection["mode"]
        bits, embedded = self._capture_geometry(route)
        for name in ("pclk_falling", "hsync_high", "vsync_high"):
            boolean(selection[name], "Capture " + name)
        integer(selection["pixel_clock_hz"], 1, self.capture["pixel_clock_max_hz"], "Capture PIXCLK")
        if (type(selection["frame_divisor"]) is not int or
                selection["frame_divisor"] not in self.capture["frame_divisors"]):
            fail("Capture frame_divisor is not reviewed")
        blocks = mode in {"raw-blocks", "jpeg-blocks"}
        if not blocks and selection["frame_divisor"] != 1:
            fail("Capture snapshot ignores frame division; frame_divisor must be one")
        if embedded:
            codes = selection.get("codes")
            if not isinstance(codes, (tuple, list)) or len(codes) != 4:
                fail("Embedded capture requires four explicit synchronization codes")
            for code in codes:
                integer(code, 0, 255, "Capture synchronization code")
        elif "codes" in selection:
            fail("Hardware synchronization does not select embedded codes")
        crop = selection.get("crop")
        if crop is not None:
            _fields(crop, CROP_FIELDS)
            for name in CROP_FIELDS:
                integer(crop[name], 0, self.capture["crop_limits"][name], "Capture crop " + name)
        if mode.endswith("jpeg") or mode == "jpeg-blocks":
            if bits not in self.capture["jpeg_widths"] or embedded or crop is not None:
                fail("Capture JPEG requires its reviewed width/hardware synchronization without crop")
        if blocks:
            integer(selection.get("max_service_gap_us"), 1, 1000000, "Capture maximum service gap")
        elif "max_service_gap_us" in selection:
            fail("Capture maximum service gap belongs to continuous storage blocks")

    def _validate_audio(self, selection, route):
        mode = selection["mode"]
        controller = self.audio["controllers"].get(route["controller"])
        if controller is None:
            fail("I2S requires a reviewed serializer controller")
        continuous = mode.endswith("-blocks")
        if continuous:
            integer(selection.get("max_sample_rate_hz"), 1,
                    self.audio["sample_rate_hz"][1], "I2S maximum external sample rate")
            integer(selection.get("max_service_gap_us"), 1, 1000000, "I2S maximum service gap")
        elif {"max_sample_rate_hz", "max_service_gap_us"} & selection.keys():
            fail("Finite I2S does not select continuous scheduling bounds")
        if selection["standard"] not in STANDARDS:
            fail("I2S standard requires Philips, MSB, LSB or PCM short/long")
        if (type(selection["sample_bits"]) is not int or
                selection["sample_bits"] not in self.audio["sample_bits"]):
            fail("I2S sample_bits is not reviewed")
        if (type(selection["slot_bits"]) is not int or
                selection["slot_bits"] not in self.audio["slot_bits"] or
                selection["sample_bits"] > selection["slot_bits"]):
            fail("I2S slot_bits must contain the selected sample")
        for name in ("mclk", "cpol_high"):
            boolean(selection[name], "I2S " + name)
        if mode.startswith("master-"):
            for name in ("sample_rate_hz", "pll_n", "pll_r"):
                integer(selection.get(name), *self.audio[name], "I2S " + name)
            integer(selection.get("max_error_ppm"), 0, 100000, "I2S max_error_ppm")
        elif selection["mclk"] or {"sample_rate_hz", "pll_n", "pll_r", "max_error_ppm"} & selection.keys():
            fail("Slave I2S does not select a PLL, MCLK or a fabricated rate")
        roles = ("ws", "ck", "sd")
        if mode.removesuffix("-blocks").endswith("duplex"):
            roles += ("ext_sd",)
        if selection["mclk"]:
            roles += ("mclk",)
        if (tuple(pin["function"] for pin in route["pins"]) != roles or
                any(pin["af"] not in controller[pin["function"]]
                    for pin in route["pins"])):
            fail("I2S route must select exactly its data, optional extension and MCLK roles")

    def resolve_fields(self, selection, route, clock, clock_plan):
        if route["kind"] == "capture":
            numerator, denominator = self.capture["pixel_core_ratio"]
            if selection["pixel_clock_hz"] * denominator > clock["core_hz"] * numerator:
                fail("Capture PIXCLK/HCLK exceeds its reviewed ratio")
            bits, embedded = self._capture_geometry(route)
            return dict(bits=bits, embedded=embedded,
                        codes=tuple(selection.get("codes", (0, 0, 0, 0))),
                        crop=selection.get("crop"),
                        max_service_gap_us=selection.get("max_service_gap_us", 0))
        master = selection["mode"].startswith("master-")
        continuous = selection["mode"].endswith("-blocks")
        bounds = dict(continuous=continuous,
                      max_sample_rate_hz=selection.get("max_sample_rate_hz", 0),
                      max_service_gap_us=selection.get("max_service_gap_us", 0))
        if not master:
            return dict(pll_input_hz=0, pll_m=0, pll_hse=False, divider=2, odd=False,
                        rate_numerator=0, rate_denominator=0, sample_rate_hz=0,
                        pll_n=0, pll_r=0, max_error_ppm=0, **bounds)
        parameters = clock_plan.get("parameters") if clock_plan is not None else None
        if parameters is None:
            fail("I2S requires the selected System PLL source and M plan")
        source, m = parameters["input_hz"], parameters["pll_m"]
        n, r = selection["pll_n"], selection["pll_r"]
        vco = Fraction(source * n, m)
        if (not self.audio["pll_input_hz"][0] <= Fraction(source, m) <= self.audio["pll_input_hz"][1] or
                not self.audio["pll_vco_hz"][0] <= vco <= self.audio["pll_vco_hz"][1] or
                vco / r > self.audio["pll_output_max_hz"]):
            fail("I2S PLL input, VCO or output is outside the reviewed limits")
        channels = 1 if selection["standard"].startswith("pcm-") else 2
        factor = channels * (self.audio["mclk_channel_factor"]
                             if selection["mclk"] else selection["slot_bits"])
        ideal = vco / (r * factor * selection["sample_rate_hz"])
        divider = (ideal.numerator * 2 + ideal.denominator) // (ideal.denominator * 2)
        if not self.audio["prescaler"][0] <= divider <= self.audio["prescaler"][1]:
            fail("I2S prescaler is outside its reviewed divider range")
        actual = vco / (r * factor * divider)
        if actual > self.audio["sample_rate_hz"][1]:
            fail("I2S actual sample rate exceeds the electrical limit")
        if continuous and actual > bounds["max_sample_rate_hz"]:
            fail("I2S actual sample rate exceeds its continuous clock bound")
        error = abs(actual - selection["sample_rate_hz"]) / selection["sample_rate_hz"]
        if error * 1000000 > selection["max_error_ppm"]:
            fail("I2S actual sample rate exceeds the explicit ppm bound")
        return dict(pll_input_hz=source, pll_m=m,
                    pll_hse=parameters["source"] in self.audio["external_sources"],
                    divider=divider // 2,
                    odd=bool(divider & 1), rate_numerator=actual.numerator,
                    rate_denominator=actual.denominator, **bounds)

    def dma_paths(self, route, mode):
        paths = tuple(route_dma(route, mode))
        expected = 2 if route["kind"] == "audio" and mode.removesuffix("-blocks").endswith("duplex") else 1
        if len(paths) != expected or len(set(path.rsplit(":", 1)[0] for path in paths)) != len(paths):
            fail("Capture/audio DMA paths must match distinct selected directions")
        return paths
