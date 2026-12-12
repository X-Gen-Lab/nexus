"""Static external-memory IP policies driven by sealed package facts.

No policy chooses a family, pad, address window or device part. The selected
package supplies those identities; these algorithms validate supported IP and
external-device protocol invariants before the immutable graph is published.
"""
from collections.abc import Mapping
from dataclasses import dataclass

from tools.configure import board_hardware
from tools.configure.contracts import SERIAL_FLASH_FIELDS
from tools.configure.dependencies import policy_digest, use_policy
from tools.configure.pinmux import FixedRoutePinMuxPolicy, NumericPinMuxPolicy
from tools.configure.providers.common import fail, integer
from tools.configure.records import freeze

POLICY_SHA256 = policy_digest()


def _sdram_policy():
    from . import sdram
    return use_policy(sdram)


def _parallel_memory_policy():
    from . import parallel_memory
    return use_policy(parallel_memory)


def _serial_nor_policy():
    from . import serial_nor
    return use_policy(serial_nor)


def _graphics_policy():
    from . import graphics
    return use_policy(graphics)


def _fields(value, required, optional=()):
    if (not isinstance(value, Mapping) or not set(required).issubset(value) or
            set(value) - set(required) - set(optional)):
        fail("External memory policy requires exact named fields")


def _names(values, label):
    if (not isinstance(values, (list, tuple)) or not values or
            any(not isinstance(item, str) or not item for item in values) or
            len(set(values)) != len(values)):
        fail("External memory " + label + " requires distinct names")


def _first_nand_bank(hardware):
    return min(int(key) for key in hardware["nand_chip_selects"])


def _controller(value, *, pinmux):
    common = {"ip", "modes", "max_hclk_hz", "contexts"}
    ip = value.get("ip") if isinstance(value, Mapping) else None
    fixed = isinstance(pinmux, FixedRoutePinMuxPolicy)
    if fixed and ip != "async-banked-v1":
        fail("Fixed-route pinmux supports asynchronous banked memory")
    if ip == "async-banked-v1":
        selector = set() if fixed else {"alternate"}
        _fields(value, common | selector | {"max_burst_hz", "signal_prefix",
            "chip_selects", "nand_chip_selects", "nand_latches", "window_origin", "bank_stride",
            "nand_origin", "nand_stride", "nand_window_bytes"})
        if not isinstance(value["signal_prefix"], str) or not value["signal_prefix"]:
            fail("Banked IP requires an explicit signal prefix")
        _fields(value["chip_selects"], {"1", "2", "3", "4"})
        _names(tuple(value["chip_selects"].values()), "chip select signals")
        if not isinstance(value["nand_chip_selects"], Mapping) or set(value["nand_chip_selects"]) not in ({"1", "2"}, {"2", "3"}):
            fail("NAND requires two contiguous physical bank numbers")
        _names(tuple(value["nand_chip_selects"].values()), "NAND chip select signals")
        _names(value["nand_latches"], "NAND latch signals")
        for name in ("max_burst_hz", "window_origin", "bank_stride", "nand_origin",
                     "nand_stride", "nand_window_bytes"):
            integer(value[name], 1, 0xffffffff, "External memory " + name)
    elif ip == "sdram-v1":
        _fields(value, common | {"alternate"}, {"max_row_bits"})
        integer(value.get("max_row_bits", 12), 11, 13, "SDRAM controller row limit")
    elif ip == "serial-psram-window-v1":
        _fields(value, common | {"alternate"})
    elif ip == "serial-nor-v1":
        _fields(value, common)
    else:
        fail("External memory IP has no reviewed policy: " + str(ip))
    if "alternate" in value:
        pinmux.validate(value["alternate"], "External memory alternate")
    integer(value["max_hclk_hz"], 1, 0xffffffff, "External memory HCLK limit")
    _names(value["modes"], "controller modes")
    modes = {"async-banked-v1": {"async16", "external-memory"},
             "sdram-v1": {"sdram-controller"},
             "serial-psram-window-v1": {"sqpi-psram"},
             "serial-nor-v1": {"qspi-indirect-sdr", "qspi-indirect-dma"}}[ip]
    if set(value["modes"]) - modes:
        fail("External controller mode has no reviewed IP policy")
    _fields(value["contexts"], set(value["modes"]))
    for context in value["contexts"].values():
        _fields(context, {"backends", "clock_profiles"})
        _names(context["backends"], "execution backends")
        _names(context["clock_profiles"], "execution clock profiles")


def _endpoint(value, controllers):
    common = {"controller", "kind", "modes", "protocol"}
    protocols = {
        "fixed-window": {"bank", "address", "bytes"},
        "parallel16": {"bank", "command_address", "data_address"},
        "psram": set(), "nor-cfi": set(), "raw-nand": {"bank"},
        "sdram": {"address"},
        "serial-psram": {"address", "bytes", "functions", "fixed_parameters"},
        "serial-nor-read": {"part", "max_read_hz", "cs_high_ns", "functions"},
    }
    protocol = value.get("protocol") if isinstance(value, Mapping) else None
    if protocol not in protocols:
        fail("External endpoint protocol has no reviewed policy")
    _fields(value, common | protocols[protocol],
            {"raw-nand": {"extra_functions", "fixed_options"},
             "sdram": {"bank", "fixed_parameters"}, "fixed-window": {"timing"},
             "parallel16": {"bus_review"}}.get(protocol, ()))
    if protocol == "sdram":
        integer(value.get("bank", 1), 0, 2, "SDRAM bank")
        if "fixed_parameters" in value:
            hardware = controllers.get(value["controller"], {})
            hclk = hardware.get("max_hclk_hz", 0)
            _sdram_policy().validate(value["fixed_parameters"], hclk_hz=hclk, max_hclk_hz=hclk,
                           max_row_bits=hardware.get("max_row_bits", 12))
    if protocol == "serial-psram":
        _names(value["functions"], "serial PSRAM functions")
        if len(value["functions"]) != 6:
            fail("Serial PSRAM requires clock, chip select and four data pads")
        plan = value["fixed_parameters"]
        _fields(plan, {"part", "max_sck_hz", "powerup_us", "reset_ns", "page_bytes",
                       "max_cs_low_us", "cs_high_ns"})
        if not isinstance(plan["part"], str) or not plan["part"]:
            fail("Serial PSRAM requires one exact fitted part")
        for name in set(plan) - {"part"}:
            integer(plan[name], 1, 0xffffffff, "Serial PSRAM " + name)
    if "timing" in value:
        _parallel_memory_policy().validate_timing(value["timing"])
    if "bus_review" in value:
        review = value["bus_review"]
        _fields(review, {"dc_address_line", "read_timing", "write_timing"})
        line = integer(review["dc_address_line"], 0, 24, "16-bit panel data/command address line")
        if value["data_address"] != value["command_address"] + (2 << line):
            fail("16-bit panel data address must select the exact external D/C address line")
        for key in ("read_timing", "write_timing"):
            _parallel_memory_policy().validate_timing(review[key])
    if value["controller"] not in controllers:
        fail("External endpoint references an undeclared controller")
    expected = ("serial-psram-window-v1" if protocol == "serial-psram" else
                "sdram-v1" if protocol == "sdram" else
                "serial-nor-v1" if protocol == "serial-nor-read" else "async-banked-v1")
    if controllers[value["controller"]]["ip"] != expected:
        fail("External endpoint protocol differs from its controller IP")
    _names(value["modes"], "endpoint modes")
    kinds, modes = {
        "fixed-window": ({"memory_window"}, {"cpu-window", "startup-memory"}),
        "parallel16": ({"parallel16"}, {"8080-16"}),
        "psram": ({"memory_window"}, {"psram-window"}),
        "nor-cfi": ({"flash_async"}, {"nor-cfi"}),
        "raw-nand": ({"nand"}, {"raw-page", "raw-read-page"}),
        "serial-psram": ({"memory_window"}, {"cpu-window"}),
        "sdram": ({"memory_window"}, {"cpu-window", "graphics-owned", "cpu-graphics-exclusive"}),
        "serial-nor-read": ({"flash_async", "mapped_storage"},
                            {"nor-indirect", "nor-indirect-quad-read", "nor-mapped-cpu"}),
    }[protocol]
    if value["kind"] not in kinds or set(value["modes"]) - modes:
        fail("External endpoint kind/mode contradicts its protocol")
    if protocol == "serial-nor-read" and (
            (value["kind"] == "mapped_storage") != (set(value["modes"]) == {"nor-mapped-cpu"})):
        fail("Mapped and command Flash endpoints require distinct protocol profiles")
    if value["kind"] not in {"memory_window", "parallel16", "flash_async", "nand", "mapped_storage"}:
        fail("External endpoint kind has no maintained public contract")
    for name in ("address", "bytes", "command_address", "data_address", "max_read_hz", "cs_high_ns"):
        if name in value:
            integer(value[name], 1, 0xffffffff, "External endpoint " + name)
    if "bank" in value and protocol != "sdram":
        integer(value["bank"], 1, 4, "External endpoint bank")
    if protocol in {"fixed-window", "parallel16"}:
        hardware = controllers[value["controller"]]
        origin = hardware["window_origin"] + (value["bank"] - 1) * hardware["bank_stride"]
        address = value["address"] if protocol == "fixed-window" else value["command_address"]
        if address != origin or (protocol == "fixed-window" and value["bytes"] > hardware["bank_stride"]):
            fail("External endpoint window contradicts its physical bank")
        if protocol == "parallel16" and not origin <= value["data_address"] < origin + hardware["bank_stride"]:
            fail("Parallel data address escapes its physical bank")
    if protocol == "raw-nand" and (str(value["bank"]) not in controllers[value["controller"]]["nand_chip_selects"] or len(value["modes"]) != 1):
        fail("Raw NAND requires one reviewed NAND bank")
    if "extra_functions" in value:
        _names(value["extra_functions"], "raw NAND auxiliary pad functions")
    if "fixed_options" in value:
        fixed = value["fixed_options"]
        _fields(fixed, {"parameters", "geometry", "ready_delay_us"})
        hardware = controllers[value["controller"]]
        _parallel_memory_policy().validate_parameters(
            fixed["parameters"], True, hclk_hz=hardware["max_hclk_hz"],
            max_burst_hz=hardware["max_burst_hz"], nand_first=_first_nand_bank(hardware))
        _parallel_memory_policy().validate_protocol(fixed, "nand", fixed["parameters"])
        integer(fixed["ready_delay_us"], 1, 1000000, "NAND busy assertion bound")
    if protocol == "serial-nor-read":
        if not isinstance(value["part"], str) or not value["part"]:
            fail("Serial NOR requires one explicitly reviewed part")
        _names(value["functions"], "serial NOR functions")


def _rgb_roles(bits):
    roles = {"hsync", "vsync", "clk", "de"}
    for channel, count in zip("rgb", bits):
        roles.update(channel + str(index) for index in range(8 - count, 8))
    return roles


def _graphics(value, controllers, *, pinmux):
    display = {"display_controller", "display_routes", "alternate", "max_pixel_hz", "clock_path"}
    image = {"image_controller", "image_route"}
    _fields(value, {"memory_producers"}, display | image | {"image_modes", "alternate_overrides", "fixed_display"})
    if not (display <= value.keys() or image <= value.keys()):
        fail("Graphics requires an explicitly selected display or image engine")
    for fields in (display, image):
        if fields & value.keys() and not fields <= value.keys():
            fail("Incomplete graphics engine facts")
    for key in ("display_controller", "image_controller", "image_route"):
        if key in value and (not isinstance(value[key], str) or not value[key]):
            fail("Graphics requires explicit controller and route identities")
    if "image_modes" in value:
        _names(value["image_modes"], "image modes")
        if "image_controller" not in value or set(value["image_modes"]) - {"irq-blit", "polled-fill-copy", "polled-compose", "polled-indexed-l8"}:
            fail("Unknown graphics image mode")
    if {"alternate_overrides", "fixed_display"} & value.keys() and "display_routes" not in value:
        fail("Graphics alternates require display routes")
    if "display_controller" in value:
        pinmux.validate(value["alternate"], "Graphics alternate")
        integer(value["max_pixel_hz"], 1, 0xffffffff, "Graphics pixel clock limit")
        _names(value["clock_path"], "pixel clock path")
        routes = value["display_routes"]
        overrides = value.get("alternate_overrides", {})
        if not isinstance(routes, Mapping) or not routes:
            fail("Graphics requires explicit reviewed wire profiles")
        if not isinstance(overrides, Mapping) or set(overrides) - routes.keys():
            fail("Graphics alternate overrides require reviewed display routes")
        fixed = value.get("fixed_display", {})
        if not isinstance(fixed, Mapping) or set(fixed) - routes.keys():
            fail("Fixed display profiles require reviewed routes")
        for profile in fixed.values():
            _fields(profile, {"timing", "layers", "memory_window_required", "drain_us"})
            integer(profile["drain_us"], 1, (1 << 64) - 2, "Fixed display retirement budget")
            if type(profile["memory_window_required"]) is not bool:
                fail("Fixed display requires an explicit memory selection policy")
            _graphics_policy().validate_timing(profile["timing"])
            _graphics_policy().validate_layers(profile["layers"], profile["timing"])
        for name, bits in routes.items():
            if (not isinstance(bits, (tuple, list)) or len(bits) != 3 or
                    any(type(item) is not int or not 1 <= item <= 8 for item in bits)):
                fail("Graphics RGB route requires explicit three channel widths")
            signals = overrides.get(name, {})
            if not isinstance(signals, Mapping) or set(signals) - _rgb_roles(bits):
                fail("Graphics alternate overrides require exact routed signal roles")
            for alternate in signals.values():
                pinmux.validate(alternate, "Graphics signal alternate")
    if not isinstance(value["memory_producers"], (list, tuple)):
        fail("Graphics memory producers require explicit records")
    for producer in value["memory_producers"]:
        _fields(producer, {"controller", "mode", "endpoint_mode"}, {"consumers"})
        kinds = producer.get("consumers", ("display", "image"))
        _names(kinds, "graphics memory consumers")
        if set(kinds) - {"display", "image"}:
            fail("Graphics memory producers require reviewed consumer kinds")
        controller = controllers.get(producer["controller"])
        if controller is None or producer["mode"] not in controller["modes"]:
            fail("Graphics producer differs from a declared memory controller")


@dataclass(frozen=True)
class ExternalBusPad:
    """Canonical private pad binding with an optional cold snapshot index."""
    pad: object
    snapshot_index: int | None


@dataclass(frozen=True)
class ExternalEndpointBinding:
    """Derived protocol quantities; endpoint parameters remain canonical."""
    program_unit: int = 0
    program_flags: object = 0


@dataclass(frozen=True)
class ExternalBusPolicy:
    controllers: Mapping
    endpoints: Mapping
    graphics: Mapping
    packages: Mapping

    @classmethod
    def from_validated(cls, value, *, pinmux):
        if not isinstance(pinmux, (NumericPinMuxPolicy, FixedRoutePinMuxPolicy)):
            fail("External memory requires a fixed-route or numeric pinmux policy")
        _fields(value, {"schema_version", "controllers", "endpoints"}, {"graphics", "packages"})
        if type(value["schema_version"]) is not int or value["schema_version"] != 1:
            fail("Unsupported external-memory policy schema")
        controllers, endpoints = value["controllers"], value["endpoints"]
        if not isinstance(controllers, Mapping) or not isinstance(endpoints, Mapping):
            fail("External memory requires named controller and endpoint facts")
        for controller in controllers.values():
            _controller(controller, pinmux=pinmux)
        for endpoint in endpoints.values():
            _endpoint(endpoint, controllers)
        if "graphics" in value:
            if not isinstance(pinmux, NumericPinMuxPolicy):
                fail("Graphics requires a selected numeric pinmux policy")
            _graphics(value["graphics"], controllers, pinmux=pinmux)
        packages = value.get("packages", {})
        if not isinstance(packages, Mapping):
            fail("External package extents require an explicit named mapping")
        for name, count in packages.items():
            if not isinstance(name, str) or not name:
                fail("External package requires its exact physical identity")
            integer(count, 1, 0xffff, "External package pin count")
        return cls(freeze(controllers), freeze(endpoints), freeze(value.get("graphics", {})),
                   freeze(packages))

    def _profile_parent_modes(self, profile, mode):
        modes = tuple(self.controllers[profile["controller"]]["modes"])
        if profile["protocol"] in {"psram", "nor-cfi", "raw-nand"}:
            return tuple(parent for parent in modes if parent == "external-memory")
        if mode == "startup-memory":
            return tuple(parent for parent in modes if parent == "async16")
        if profile["protocol"] == "serial-nor-read" and mode == "nor-mapped-cpu":
            return tuple(parent for parent in modes if parent == "qspi-indirect-sdr")
        return modes

    def interface_parent_modes(self, controller, kind, mode):
        """Reference endpoint support to its authored physical parent mechanism.

        This query creates no endpoint constructor and selects no C layout or
        implementation tag. Primary software bindings remain that authority.
        """
        if controller not in self.controllers:
            return ()
        selected = set()
        for profile in self.endpoints.values():
            if (profile["controller"] == controller and profile["kind"] == kind and
                    mode in profile["modes"]):
                selected.update(self._profile_parent_modes(profile, mode))
        return tuple(parent for parent in self.controllers[controller]["modes"]
                     if parent in selected)

    def _profile(self, device, controller, bindings, routes):
        binding = bindings.get(device["binding"])
        if binding is None:
            fail("External memory requires an explicit Board endpoint binding")
        route = routes[binding["route"]]
        profile = self.endpoints.get(route["id"])
        hardware = self.controllers.get(controller["controller"])
        mode = device.get("mode")
        if mode is None and profile is not None and len(profile["modes"]) == 1:
            mode = profile["modes"][0]
        if (profile is None or hardware is None or
                profile["controller"] != controller["controller"] or
                route["controller"] != controller["controller"] or
                controller["mode"] not in hardware["modes"] or
                route["kind"] != profile["kind"] or
                device["driver"] != profile["kind"] + "-endpoint" or
                mode not in profile["modes"] or
                mode not in route["modes"] or
                controller["mode"] not in self._profile_parent_modes(profile, mode)):
            fail("External endpoint differs from its reviewed package route")
        if "alternate" in hardware and any(pin["af"] != hardware["alternate"] for pin in route["pins"]):
            fail("External endpoint alternate differs from its reviewed IP")
        if profile["protocol"] in {"serial-psram", "serial-nor-read"}:
            actual = [pin["function"] for pin in route["pins"]]
            if len(actual) != len(profile["functions"]) or set(actual) != set(profile["functions"]):
                fail("Serial memory requires the exact functions of its selected profile")
        return binding, route, profile, hardware

    @staticmethod
    def _bank_pins(kind, parameters, route, hardware, profile):
        p, prefix = parameters, hardware["signal_prefix"]
        roles = {"D" + str(index) for index in range(p["width"])} | {"NOE", "NWE"}
        selects = hardware["nand_chip_selects"] if kind == "nand" else hardware["chip_selects"]
        roles.add(selects[str(p["bank"])])
        if kind == "nand":
            roles.update(hardware["nand_latches"])
        else:
            roles.update("A" + str(index) for index in
                         range(p["width"] if p["multiplexed"] else 0, p["address_lines"]))
            if p["multiplexed"]:
                roles.add("NL")
            if p["byte_lanes"]:
                roles.update("NBL" + str(index) for index in range(p["width"] // 8))
            if p["burst_read"]:
                roles.add("CLK")
        if p["wait_signal"] or p.get("asynchronous_wait", False):
            roles.add("NWAIT")
        available = {pin["function"]: pin for pin in route["pins"]}
        required = {prefix + role for role in roles}
        required.update(profile.get("extra_functions", ()))
        if not required.issubset(available):
            fail("Banked memory pads unavailable on exact package/route")
        return [available[name] for name in sorted(required)]

    def resolve_endpoint(self, device, controller, *, authored_kind, bindings,
                         routes, claim, board_conditions, clock=None):
        binding, route, profile, hardware = self._profile(device, controller, bindings, routes)
        if authored_kind != profile["kind"]:
            fail("Authored external endpoint kind differs from reviewed route")
        board_hardware.require_binding(binding, board_conditions)
        protocol = profile["protocol"]
        if not isinstance(clock, Mapping) or "core_hz" not in clock:
            fail("External memory requires the selected System HCLK")
        hclk = clock["core_hz"]
        integer(hclk, 1, hardware["max_hclk_hz"], "External memory selected HCLK")
        if protocol in {"fixed-window", "parallel16"}:
            if "parameters" in device:
                fail("Legacy SRAM/LCD rejects generic parameters")
            _parallel_memory_policy().validate_timing(device["read_timing"])
            _parallel_memory_policy().validate_timing(device["write_timing"])
            if "bus_review" in profile:
                review = profile["bus_review"]
                dc = hardware["signal_prefix"] + "A" + str(review["dc_address_line"])
                if (dc not in {pad["function"] for pad in route["pins"]} or
                        any(device[key] != review[key] for key in ("read_timing", "write_timing"))):
                    fail("Panel data/command route and read/write timing must match the reviewed bus")
            if "timing" in profile and any(device[key] != profile["timing"]
                    for key in ("read_timing", "write_timing")):
                fail("External SRAM timing differs from the reviewed device and clock")
            for name in ("address", "bytes", "command_address", "data_address"):
                if name in profile:
                    device[name] = profile[name]
            suffix = "bank" + str(profile["bank"])
        elif protocol in {"psram", "nor-cfi", "raw-nand"}:
            device["mode"] = {"psram": "psram-window", "nor-cfi": "nor-cfi", "raw-nand": profile["modes"][0]}[protocol]
            p = device.get("parameters")
            nand = protocol == "raw-nand"
            _parallel_memory_policy().validate_parameters(p, nand, hclk_hz=hclk,
                                                max_burst_hz=hardware["max_burst_hz"], nand_first=_first_nand_bank(hardware))
            self._bank_pins(authored_kind, p, route, hardware, profile)
            _parallel_memory_policy().validate_protocol(device, authored_kind, p)
            if nand:
                if p["bank"] != profile["bank"]:
                    fail("NAND bank differs from route")
                if any(device.get(key) != expected for key, expected in
                       profile.get("fixed_options", {}).items()):
                    fail("NAND options differ from the exact reviewed device")
                integer(device["ready_delay_us"], 1, 1000000, "NAND busy assertion bound")
                device.update(address=hardware["nand_origin"] + (p["bank"] - _first_nand_bank(hardware)) * hardware["nand_stride"],
                              bytes=hardware["nand_window_bytes"])
            else:
                _parallel_memory_policy().validate_timing(device["read_timing"])
                _parallel_memory_policy().validate_timing(device["write_timing"])
                if not p["extended_mode"] and device["read_timing"] != device["write_timing"]:
                    fail("Disabled EXTMOD requires identical read/write timing")
                device.update(address=hardware["window_origin"] + (p["bank"] - 1) * hardware["bank_stride"], bytes=p["bytes"])
                p["access_mode"] = "ABCD".index(p["access_mode"])
            suffix = ("nand" if nand else "bank") + str(p["bank"])
            selects = hardware["nand_chip_selects"] if nand else hardware["chip_selects"]
            signal = hardware["signal_prefix"] + selects[str(p["bank"])]
            cs = next(pin["pin"] for pin in route["pins"] if pin["function"] == signal)
            claim("ip:" + controller["controller"] + "/cs-" + cs,
                  device["id"], controller["mode"], route["id"])
        elif protocol == "serial-psram":
            if (set(device) != {"id", "controller", "driver", "binding", "mode", "parameters"} or
                    device["parameters"] != profile["fixed_parameters"]):
                fail("Serial PSRAM requires the reviewed part, reset and CE timing")
            timing = device["parameters"]
            divisor = (hclk + timing["max_sck_hz"] - 1) // timing["max_sck_hz"]
            if not 2 <= divisor <= 16 or 96 * divisor * 1000000 >= hclk * timing["max_cs_low_us"]:
                fail("Serial PSRAM ID command exceeds the clock or chip-enable bounds")
            device.update(address=profile["address"], bytes=profile["bytes"], clock_divisor=divisor)
            suffix = "bank0-region0"
        elif protocol == "sdram":
            if set(device) != {"id", "controller", "driver", "binding", "mode", "parameters"}:
                fail("SDRAM requires one explicit parameter-based bank window")
            if "fixed_parameters" in profile and device["parameters"] != profile["fixed_parameters"]:
                fail("SDRAM parameters differ from the reviewed fitted device and clock")
            _sdram_policy().validate(device["parameters"], hclk_hz=hclk, max_hclk_hz=hardware["max_hclk_hz"],
                           max_row_bits=hardware.get("max_row_bits", 12))
            device["address"] = profile["address"]
            suffix = "bank" + str(profile.get("bank", 1)) + "/data-window"
        else:
            if set(device) != SERIAL_FLASH_FIELDS | {"id", "driver"}:
                fail("QSPI requires one explicit indirect Flash endpoint")
            self.validate_serial(device["parameters"], hclk_hz=hclk,
                controller=controller["controller"], route=route["id"], mode=device["mode"])
            suffix = "flash1"
        claim("ip:" + controller["controller"] + "/" + suffix,
              device["id"], controller["mode"], route["id"])

    def complete_controller(self, controller, children, *, claim, bindings, routes):
        hardware = self.controllers.get(controller["controller"])
        if hardware is None or not children:
            fail("External bus requires at least one explicit bank endpoint")
        if hardware["ip"] != "async-banked-v1" and len(children) != 1:
            fail("External controller requires exactly one explicit endpoint")
        selected = {}
        for child in children:
            _, route, profile, _ = self._profile(child, controller, bindings, routes)
            p = child.get("parameters")
            pads = (self._bank_pins(profile["kind"], p, route, hardware, profile)
                    if hardware["ip"] == "async-banked-v1" and p is not None else route["pins"])
            for pin in pads:
                if pin["pin"] in selected and selected[pin["pin"]] != pin:
                    fail("External shared pad has inconsistent selected route facts")
                selected[pin["pin"]] = pin
        controller["pins"] = [selected[name] for name in sorted(selected,
                              key=lambda name: (name[1], int(name[2:])))]
        for pin in controller["pins"]:
            claim("pin:" + pin["pin"], controller["id"], controller["mode"], controller["route"])

    def binding_values(self, item, configuration):
        """Project private assembly leaves from canonical endpoint/physical facts."""
        if item.kind not in {"external_bus", "display", "image"}:
            return {}
        if configuration is None:
            fail("External private binding requires its selected configuration")
        from tools.configure.memory import dma_region_bindings
        values = {}
        if item.kind == "external_bus":
            hardware = self.controllers.get(item.controller)
            if hardware is None:
                fail("External private binding requires an admitted controller")
            if hardware["ip"] == "async-banked-v1":
                package = configuration.physical_part.package
                if package not in self.packages:
                    fail("External bus lacks its exact package extent")
                values["package_pins"] = self.packages[package]
                pads = configuration.provider_context.binding_policy.pad_bindings(item.pins)
                startup = configuration.provider_context.domain_policies.EXTERNAL_MEMORY
                retained = set(startup.excluded_pins(configuration)) if startup is not None else set()
                cold = tuple(pad for pad in pads if pad.identity not in retained)
                indexes = {pad.identity: index for index, pad in enumerate(cold)}
                values.update(pins=tuple(ExternalBusPad(pad, indexes.get(pad.identity))
                                        for pad in pads), cold_pads=cold, has_cold_pads=bool(cold))
                from tools.configure.generation.calls import Symbol
                endpoints = {}
                for child in configuration.devices:
                    if child.controller != item.id:
                        continue
                    unit, flags = 0, 0
                    if child.driver == "flash_async-endpoint":
                        unit = child.options.parameters.width // 8
                        if child.options.nor.requires_fresh_erase:
                            flags = Symbol("NX_FLASH_PROGRAM_REQUIRES_FRESH_ERASE")
                    endpoints[child.id] = ExternalEndpointBinding(unit, flags)
                values["endpoints"] = freeze(endpoints)
            if hardware["ip"] == "serial-nor-v1" and item.mode == "qspi-indirect-dma":
                lanes = tuple(lane for lane in configuration.dma_topology.lanes
                              if lane.owner == item.id)
                bindings = configuration.provider_context.binding_policy.dma_bindings(lanes)
                engines = {lane.registers for lane in bindings}
                if len(engines) != 1:
                    fail("Serial Flash DMA requires one exact selected engine")
                values["readable_regions"] = dma_region_bindings(configuration,
                    include_flash=True, engine=next(iter(engines)))
        else:
            from tools.configure.dma_topology import DmaMemoryBindingIR
            from tools.configure.generation.calls import Flags, Symbol
            regions = dma_region_bindings(configuration)
            endpoint = None
            if item.options.memory_window is not None:
                endpoint = next((child for child in configuration.devices
                                 if child.id == item.options.memory_window), None)
                owner = next((parent for parent in configuration.controllers
                              if endpoint is not None and parent.id == endpoint.controller), None)
                if (endpoint is None or endpoint.driver != "memory_window-endpoint" or
                        owner is None or not any(owner.controller == grant["controller"] and
                            owner.mode == grant["mode"] and endpoint.options.mode == grant["endpoint_mode"]
                            for grant in self.graphics.get("memory_producers", ()))):
                    fail("Graphics binding lacks its exact granted memory endpoint")
                permissions = (Symbol("NX_DMA_MEMORY_READ") if item.kind == "display" else
                    Flags((Symbol("NX_DMA_MEMORY_READ"), Symbol("NX_DMA_MEMORY_WRITE"))))
                regions += (DmaMemoryBindingIR(endpoint.options.address,
                                              endpoint.options.bytes, permissions),)
            values.update(regions=regions, graphics_endpoint=endpoint,
                          graphics_owner=endpoint.controller if endpoint is not None else None)
        return {"external_bus": freeze(values)}

    def endpoint_profile(self, item, children):
        """Choose one finite layout key from already admitted public semantics."""
        if item.kind != "external_bus":
            return "default"
        hardware = self.controllers.get(item.controller)
        if hardware is None or item.mode not in hardware["modes"] or not children:
            fail("External layout requires one admitted controller and endpoints")
        if hardware["ip"] == "async-banked-v1":
            if item.mode == "external-memory":
                return "parameterized"
            return ("startup-memory" if any(getattr(child.options, "mode", None) ==
                    "startup-memory" for child in children) else "runtime")
        if len(children) != 1:
            fail("External serial/SDRAM layout requires exactly one endpoint")
        return ("cpu-map" if children[0].options.mode == "nor-mapped-cpu" else "command") if hardware["ip"] == "serial-nor-v1" else children[0].options.mode

    def validate_context(self, selection, route, *, backend, clock_profile, **unused):
        del unused
        if route["kind"] != "external_bus":
            return
        hardware = self.controllers.get(route["controller"])
        context = (hardware["contexts"].get(selection["mode"])
                   if hardware is not None else None)
        if (context is None or backend not in context["backends"] or
                clock_profile not in context["clock_profiles"]):
            fail("External memory requires its explicit backend and System clock ownership")

    def validate_serial(self, parameters, *, hclk_hz, controller, route, mode):
        hardware, profile = self.controllers[controller], self.endpoints[route]
        if (hardware["ip"] != "serial-nor-v1" or profile["controller"] != controller or
                profile["protocol"] != "serial-nor-read" or mode not in profile["modes"]):
            fail("QSPI requires a reviewed exact read profile")
        _serial_nor_policy().validate(parameters, hclk_hz=hclk_hz, max_hclk_hz=hardware["max_hclk_hz"],
                            profile=profile, mapped=mode == "nor-mapped-cpu")

    def validate_graphics(self, selection, route):
        facts = self.graphics
        if not facts:
            fail("Selected package has no graphics IP policy")
        integer(selection.get("drain_us"), 1, (1 << 64) - 2, "Graphics finite drain_us")
        polled = route["kind"] == "image" and selection["mode"] in {"polled-fill-copy", "polled-compose", "polled-indexed-l8"}
        if polled and "irq_priority" in selection:
            fail("Polled image mode cannot borrow an interrupt")
        if not polled and "irq_priority" not in selection:
            fail("Graphics requires an explicit IRQ policy")
        if "memory_window" in selection and (not isinstance(selection["memory_window"], str) or not selection["memory_window"]):
            fail("Graphics memory_window requires one selected endpoint ID")
        if route["kind"] == "image":
            if (selection["mode"] not in facts.get("image_modes", ("irq-blit",)) or
                    route["controller"] != facts.get("image_controller") or
                    route["pins"] or route["id"] != facts["image_route"]):
                fail("Image engine requires its exact pinless memory route")
            return
        bits = facts.get("display_routes", {}).get(route["id"])
        if (route["kind"] != "display" or selection["mode"] != "rgb-scanout" or
                route["controller"] != facts.get("display_controller") or bits is None):
            fail("Display requires a reviewed RGB wire route")
        roles = _rgb_roles(bits)
        alternates = facts.get("alternate_overrides", {}).get(route["id"], {})
        actual = [(pin["function"], pin["af"]) for pin in route["pins"]]
        if (len(actual) != len(roles) or {name for name, _ in actual} != roles or
                any(af != alternates.get(name, facts["alternate"]) for name, af in actual)):
            fail("Display route differs from reviewed color/control roles")
        if "timing" not in selection or "layers" not in selection:
            fail("Display requires explicit timing and physical layers")
        fixed = facts.get("fixed_display", {}).get(route["id"])
        if fixed is not None and (freeze(selection["timing"]) != fixed["timing"] or
                freeze(selection["layers"]) != fixed["layers"] or
                selection["drain_us"] != fixed["drain_us"] or
                (fixed["memory_window_required"] and "memory_window" not in selection)):
            fail("Display selections differ from the fitted panel and memory profile")
        _graphics_policy().validate_timing(selection["timing"])
        _graphics_policy().validate_layers(selection["layers"], selection["timing"])

    def validate_graphics_clock(self, selection, route, clock_plan):
        del selection
        if route["kind"] != "display":
            return
        output = clock_plan
        for key in self.graphics["clock_path"]:
            output = output.get(key) if isinstance(output, Mapping) else None
        if output is None:
            fail("Display requires the one selected System pixel clock output")
        integer(output, 1, self.graphics["max_pixel_hz"], "Display pixel clock")

    def complete_plan(self, controllers, endpoints):
        windows, owners = ({item["id"]: item for item in values} for values in (endpoints, controllers))
        dependencies, used = {}, set()
        for item in controllers:
            endpoint_id = item.get("memory_window") if item["kind"] in {"display", "image"} else None
            if endpoint_id is None:
                continue
            endpoint = windows.get(endpoint_id)
            owner = owners.get(endpoint["controller"]) if endpoint is not None else None
            if (endpoint is None or endpoint["driver"] != "memory_window-endpoint" or owner is None or
                    not any(item["kind"] in producer.get("consumers", ("display", "image")) and
                        owner.get("controller") == producer["controller"] and
                        owner.get("mode") == producer["mode"] and endpoint["mode"] == producer["endpoint_mode"]
                        for producer in self.graphics.get("memory_producers", ()))):
                fail("Graphics memory_window requires a selected graphics-owned SDRAM endpoint")
            dependencies[item["id"]] = owner["id"]
            used.add(endpoint_id)
        for endpoint in endpoints:
            if (endpoint["driver"] == "memory_window-endpoint" and endpoint.get("mode") in {"graphics-owned", "cpu-graphics-exclusive"} and endpoint["id"] not in used):
                fail("graphics-owned SDRAM requires an explicit graphics consumer")
        emitted, ordered = set(), []
        for item in controllers:
            owner = dependencies.get(item["id"])
            if owner is not None and owner not in emitted:
                ordered.append(owners[owner])
                emitted.add(owner)
            if item["id"] not in emitted:
                ordered.append(item)
                emitted.add(item["id"])
        controllers[:] = ordered
