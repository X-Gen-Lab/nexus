#!/usr/bin/env python3
"""Resolve reviewed hardware facts and emit one atomic configuration bundle.

CMake remains the authority for source targets. This tool never discovers source
code, creates workers, selects application policy, or invents a hardware route.
"""
from collections.abc import Mapping
from contextlib import nullcontext
from dataclasses import dataclass, replace
import hashlib
import json
import os
from pathlib import Path
from types import MappingProxyType, ModuleType
import re
import runpy
import subprocess
import sys
import tomllib

if __name__ == "__main__":
    sys.dont_write_bytecode = True

# Direct CLI execution binds only this checkout or relocated SDK.
if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.configure import cpu as cpu_profiles
from tools.configure import bundle, dependencies, sdk, enhanced_endpoints, packages
from tools.configure import integration_package, adc, dac, device_view
from tools.configure.ir import (
    ConfigurationIR, FactoryOptions, FlashRegionIR, MemoryBudgetIR, PhysicalPartIR,
    RuntimePowerIR, VendorDeviceIR, effective_projection, freeze, thaw)
from tools.configure import resource_graph, trigger_graph, dma_topology, board_hardware, gpio_electrical
from tools.configure import device_graph, component_catalog, pipeline, validation
from tools.configure.contracts import (
    COMPONENTS, CONTROLLER_CONTRACTS, CONTROLLER_KINDS,
    CONTROLLER_SELECTION_FIELDS,
    ENDPOINT_SELECTION_FIELDS)
from tools.configure import (
    kernel,
    memory as memory_regions,
    metadata,
    can,
    usb_device,
    ethernet,
    timer_advanced,
    secondary_controllers,
    fact_references,
    clocks,
    physical_facts
)
from tools.configure.providers import descriptor, maintained
from tools.configure.selection import (
    validate_clock_profiles, validate_interrupt_profile,
    validate_selection, validate_controller_execution, normalize_controller)
from tools.configure.providers.common import (ConfigurationError, cpu_abi, fail, integer,
                               mode_traits, route_dma,
                               sequence, validate_archive_members, vendor_device_catalog,
                               VendorDeviceProfile)

from tools.configure.validation import obj, text, identity, unique

ROOT = Path(__file__).resolve().parents[2]
UINT32_MAX = (1 << 32) - 1
KINDS = frozenset(CONTROLLER_KINDS)
IDENTIFIER = validation.IDENTIFIER
c_identity = validation.c_identity
reserved_claims = resource_graph.reserved_claims



def dependency_identity(root, relative, expected=None):
    """Validate staged development pins, or verified installed SDK identities."""
    manifest = root / sdk.MANIFEST
    if manifest.is_file():
        return sdk_dependency_identity(sdk.verify(root), relative, expected)
    else:
        checkout = root / relative
        if not (checkout / ".git").exists():
            fail(f"Initialize the locked SDK dependency: {relative}")
        environment = dict(os.environ)
        local = subprocess.run(["git", "rev-parse", "--local-env-vars"],
                               cwd=root, capture_output=True, text=True)
        if local.returncode:
            fail(f"Cannot verify SDK dependency: {relative}")
        # Hooks select their parent repository through these variables. Each
        # explicit -C checkout must instead observe its own Git identity.
        for name in local.stdout.splitlines():
            environment.pop(name, None)
        def git(directory, *arguments):
            command = subprocess.run(["git", "-C", str(directory), *arguments],
                                     capture_output=True, text=True,
                                     env=environment)
            if command.returncode:
                fail(f"Cannot verify SDK dependency: {relative}")
            return command.stdout
        # One porcelain snapshot supplies HEAD and dirty state. Every call still
        # observes the checkout and staged Gitlink afresh; no result is cached.
        status = git(checkout, "status", "--porcelain=v2", "--branch",
                     "--no-ahead-behind", "--untracked-files=normal").splitlines()
        commits = [line.removeprefix("# branch.oid ") for line in status
                   if line.startswith("# branch.oid ")]
        if (len(commits) != 1 or re.fullmatch(
                r"(?:[0-9a-f]{40}|[0-9a-f]{64})", commits[0]) is None):
            fail(f"Cannot verify SDK dependency: {relative}")
        commit = commits[0]
        # A dependency upgrade must configure before its parent commit exists.
        # Require the real index's explicit stage-0 pin, never an unstaged
        # checkout or inherited hook index. SDK publication separately requires
        # clean committed source and does not use this development selection.
        entries = git(root, "--literal-pathspecs", "ls-files", "--stage", "-z",
                      "--", relative).split("\0")
        metadata, separator, path = entries[0].partition("\t")
        if (len(entries) != 2 or entries[-1] != "" or not separator or
                path != relative or metadata.split() != ["160000", commit, "0"]):
            fail(f"SDK dependency differs from the locked Gitlink: {relative}")
        if any(line and not line.startswith("# ") for line in status):
            fail(f"SDK dependency has unrecorded changes: {relative}")
    if expected is not None and commit != expected:
        fail(f"SDK source lock contradicts actual dependency: {relative}")
    return {"path": relative, "commit": commit}


def sdk_dependency_identity(verified, relative, expected=None):
    """Consume only the caller's complete verification from this resolution."""
    record = next((item for item in verified["dependencies"]
                   if item["path"] == relative), None)
    if record is None:
        fail(f"Installed SDK has no source identity: {relative}")
    commit = record["commit"]
    if expected is not None and commit != expected:
        fail(f"SDK source lock contradicts actual dependency: {relative}")
    return {"path": relative, "commit": commit}


def imported_dependency_identity(root, relative, read):
    """Bind the verified import, without inventing an upstream Git commit."""
    lock_path = contained_file(root, relative)
    lock = read(lock_path)
    if lock_path.name != "source.lock.json":
        fail("Imported SDK requires its reviewed source.lock.json")
    for key in ("vendor", "package", "version"):
        text(lock.get(key), "Imported SDK " + key)
    # Execute the selected script afresh, even for repeated in-process builds.
    # A cached function (or a timestamp-valid .pyc) may describe older bytes.
    try:
        script = dependencies.ROOT / dependencies.VENDOR_VERIFIER
        verify = runpy.run_path(str(script))["verify"]
        verified = verify(lock_path.parent, on_member=read.capture)
    except (OSError, ValueError, TypeError) as error:
        fail(str(error))
    return {"kind": "vendor-source-import",
            "path": lock_path.parent.relative_to(root).as_posix(),
            "lock_sha256": file_digest(lock_path),
            **verified}


def validate_resource_fact(value, provider, context):
    """Validate the full physical fact before discarding DMA selectors."""
    value = text(value, context)
    if value.startswith("dma:"):
        provider.validate_dma_resource(value)
    return normalize_resource(value)


def pairs(items):
    result = {}
    for key, value in items:
        if key in result:
            raise ConfigurationError(f"Duplicate JSON key: {key}")
        result[key] = value
    return result


def _capture(snapshots, path, contents):
    if path in snapshots and snapshots[path] != contents:
        fail("Input changed after its first configuration read: " + str(path))
    snapshots[path] = contents


def load(path, snapshots=None):
    if path.is_symlink() or not path.is_file():
        raise ConfigurationError(f"Input must be a regular file: {path}")
    contents = path.read_bytes()
    if snapshots is not None:
        _capture(snapshots, path, contents)
    return _decode(path, contents)


def _decode(path, contents):
    try:
        return json.loads(contents.decode("utf-8"), object_pairs_hook=pairs,
                          parse_constant=lambda value: fail(f"Invalid number {value}"))
    except (ValueError, UnicodeDecodeError) as error:
        details = (error.details if isinstance(error, ConfigurationError) else {})
        raise ConfigurationError(f"{path}: {error}",
                                 **{**details, "source": str(path)}) from error


class _SnapshotReader(packages.FactReader):
    """One strict JSON decoder and one byte snapshot per resolution."""

    def __call__(self, path):
        if path.is_symlink() or not path.is_file():
            fail(f"Input must be a regular file: {path}")
        return super().__call__(path)

    def _decode(self, path, raw):
        return _decode(path, raw)

    def capture(self, path, contents):
        """Retain exact bytes checked by the selected source verifier."""
        _capture(self.snapshots, path, contents)


def address_range(origin, size, context):
    integer(origin, context=f"{context}.origin")
    integer(size, 1, context=f"{context}.size")
    if origin + size > UINT32_MAX + 1:
        fail(f"{context}: address overflow")
    return origin, origin + size


def file_digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def contained_file(package, name):
    text(name, "declared input")
    rel = Path(name)
    if rel.is_absolute() or ".." in rel.parts or rel.as_posix() != name:
        fail(f"Package input escapes containment: {name}")
    path = package / rel
    if any((package / Path(*rel.parts[:n])).is_symlink()
           for n in range(1, len(rel.parts) + 1)):
        fail(f"Package input follows symlink: {name}")
    if not path.is_file() or not path.resolve().is_relative_to(package):
        fail(f"Missing package input: {name}")
    return path


def _validate_physical_variant(value, provider, policy=None):
    """Validate each maintained part before any route can refer to its facts."""
    variant = obj(value, {"package", "flash", "memory"},
                  {"pins", "pad_conditions", "device", "capabilities"}, "variant")
    capabilities = variant.get("capabilities", {})
    if not isinstance(capabilities, Mapping):
        fail("Physical capabilities require named integer limits")
    for name, limit in capabilities.items():
        identity(name, "physical capability")
        integer(limit, 0, UINT32_MAX, "physical capability limit")
    if "device" in variant:
        identity(variant["device"], "device catalog ID")
    if not provider.MODEL or "pins" in variant:
        physical_facts.package_pins(
            variant.get("pins"), variant.get("pad_conditions", {}),
            getattr(provider, "CONDITIONAL_PACKAGE_PADS", {}),
            pad_facts=getattr(provider, "PAD_FACTS", None))
    text(variant["package"], "package")
    flash = obj(variant["flash"], {"origin", "size", "erase_spans"}, {"code_bytes"},
                "physical Flash")
    address_range(flash["origin"], flash["size"], "Flash")
    if "code_bytes" in flash:
        integer(flash["code_bytes"], 1, flash["size"], "physical code Flash bytes")
    memory_regions.flash_erase_spans(flash)
    memory = sequence(variant["memory"], "memory domains")
    if not memory:
        fail("At least one memory domain is required")
    for region in memory:
        obj(region, {"id", "origin", "size", "linker"},
            {"dma", "dma_engines"}, "memory")
    unique([region["id"] for region in memory], "memory IDs")
    ranges = []
    resource_graph.reserve_bytes(
        ranges, "memory", "Flash", "flash.origin",
        (flash["origin"], flash["origin"] + flash["size"]), "Overlapping physical memory domain:")
    for region in memory:
        identity(region["id"], "memory id")
        physical_facts.memory_access(region,
                                     getattr(provider, "DMA_MEMORY_ENGINES", ()))
        if type(region["linker"]) is not bool:
            fail("Memory linker facts must be boolean")
        start, end = address_range(region["origin"], region["size"], region["id"])
        resource_graph.reserve_bytes(
            ranges, "memory", region["id"], "memory." + region["id"] + ".origin",
            (start, end), f"Overlapping physical memory domain: {region['id']}")
    if sum(region["linker"] for region in memory) != 1:
        fail("Exactly one maintained default RAM linker domain is required")
    if policy is not None:
        policy.validate(variant)
    return variant


def validate_soc(soc, part, provider=None, *, catalog_device=None):
    obj(soc, {"schema_version", "id", "variants", "cpu", "irq", "clock_profiles",
              "controllers"}, {"provenance", "source_lock", "reserved_resources",
                               "can_domain", "references", "adc_group_review",
                               "clock_policy"},
        "SoC")
    integer(soc["schema_version"], 1, 1, "SoC schema")
    identity(soc["id"], "SoC id")
    if not isinstance(soc["variants"], dict) or part not in soc["variants"]:
        fail(f"Unmaintained exact part: {part}")
    provider = maintained(soc["id"]) if provider is None else provider
    # Routes can reference unselected packages too. Every physical contract must
    # be valid independently of which part this assembly happens to select.
    for exact, package in soc["variants"].items():
        identity(exact, "variant")
        _validate_physical_variant(package, provider)
    variant = soc["variants"][part]
    cpu = obj(soc["cpu"], cpu_profiles.CPU_FIELDS,
              cpu_profiles.CPU_OPTIONAL_FIELDS,
              "CPU facts")
    if cpu_abi(cpu) != provider.CPU_ABI:
        fail(f"Unsupported CPU/FPU ABI: {cpu}")
    if (type(cpu["dwt_cyccnt"]) is not bool or
            cpu["dwt_cyccnt"] != provider.DWT_CYCCNT):
        fail("DWT cycle counter differs from maintained CPU facts")
    if {key: cpu.get(key) for key in provider.CPU_FEATURES} != provider.CPU_FEATURES:
        fail("Optional CPU capabilities differ from maintained SoC facts")
    irq = obj(soc["irq"], {"priority_bits", "external_count"}, (), "IRQ facts")
    bits = integer(irq["priority_bits"], 1, 8, "IRQ priority bits")
    if bits != provider.IRQ_PRIORITY_BITS:
        fail("IRQ priority bits differ from maintained SoC facts")
    clock_policy = getattr(provider, "validate_clock_policy", None)
    if clock_policy is not None:
        clock_policy(soc.get("clock_policy"))
    count = integer(irq["external_count"], 0, 496, "External IRQ count")
    package = getattr(provider, "package", None)
    if (package is not None and "device_catalog" in package.facts and
            catalog_device is None):
        fail("Selected catalog device is required for external IRQ facts")
    if catalog_device is not None:
        if (not isinstance(catalog_device, VendorDeviceProfile) or
                variant.get("device") != catalog_device.identifier):
            fail("Selected catalog device differs from exact part facts")
        expected_count = catalog_device.external_irq_count
    else:
        expected_count = getattr(provider, "EXTERNAL_IRQ_COUNT", None)
        if expected_count is None:
            fail("Selected catalog device is required for external IRQ facts")
    if count != expected_count:
        fail("External IRQ count differs from selected device facts")
    cpu_profiles.resolve(cpu, irq, "native" if provider.MODEL else "baremetal",
                         enum_abi=provider.ENUM_ABI)
    if not isinstance(soc["controllers"], dict):
        fail("SoC controllers must be an object")
    for name, controller in soc["controllers"].items():
        identity(name, "controller")
        obj(controller, device_view.CONTROLLER_REQUIRED | {"modes"},
            device_view.CONTROLLER_OPTIONAL | {"interfaces"}, name)
        if controller["kind"] not in KINDS:
            fail(f"Unmaintained controller kind: {controller['kind']}")
        binding = next((item for item in getattr(provider, "CONTROLLER_BINDINGS", ())
                        if item.controller == name), None)
        domain = controller.get("clock_domain")
        if "clock_domain" in controller:
            identity(domain, "controller clock domain")
        if (binding is not None and controller["kind"] in ("uart", "spi") and
                domain != f"apb{binding.apb}"):
            fail(f"Controller clock domain differs from reviewed APB facts: {name}")
        for field in ("modes", "irq", "pins"):
            values = sequence(controller[field], f"{name}.{field}")
            unique(values, f"{name}.{field}")
            for value in values:
                text(value, f"{name}.{field}")
        if binding is not None:
            observed = tuple(value.removesuffix("_IRQn")
                             for value in controller["irq"])
            if observed != tuple(vector for vector, _ in binding.irqs):
                fail(f"Controller IRQ identity differs from reviewed SDK facts: {name}")
            numbers = controller.get("irq_numbers")
            if numbers is not None:
                if isinstance(numbers, Mapping):
                    if (len(numbers) != len(observed) or
                            any(not isinstance(key, str) or type(value) is not int
                                for key, value in numbers.items())):
                        fail(f"Controller IRQ numbers require exact integers: {name}")
                    actual = {key.removesuffix("_IRQn"): value
                              for key, value in numbers.items()}
                else:
                    numbers = sequence(numbers, "Controller IRQ numbers")
                    if (len(numbers) != len(observed) or
                            any(type(value) is not int for value in numbers)):
                        fail(f"Controller IRQ numbers require exact integers: {name}")
                    actual = dict(zip(observed, numbers))
                if actual != dict(binding.irqs):
                    fail(f"Controller IRQ numbers differ from reviewed SDK facts: {name}")
        if not controller["modes"]:
            fail(f"Controller {name} has no maintained mode")
        for mode in controller["modes"]:
            provider.mode_implementation(controller["kind"], mode, name)
        # Primary kind names the existing default public interface. Reviewed
        # personalities share this physical controller and its resource claim.
        from tools.configure.contracts import FACT_INTERFACE_KINDS
        interfaces = obj(controller.get("interfaces", {}), (), FACT_INTERFACE_KINDS,
                         name + ".interfaces")
        if controller["kind"] in interfaces:
            fail("Controller interfaces cannot repeat its primary kind")
        reviewed = getattr(provider, "CONTROLLER_INTERFACES", {}).get(name, {})
        if set(interfaces) != set(reviewed):
            fail("Controller interfaces differ from reviewed provider facts")
        for kind, modes in interfaces.items():
            modes = sequence(modes, name + ".interfaces." + kind)
            unique(modes, "controller interface modes")
            if not modes or tuple(modes) != reviewed[kind]:
                fail("Controller interface modes differ from reviewed facts")
            for mode in modes:
                provider.mode_implementation(kind, text(mode, "interface mode"), name)
        for resource in sequence(controller.get("resources", []),
                                 f"{name}.resources"):
            validate_resource_fact(resource, provider, "SoC resource")
    can.validate_soc(soc, provider)
    usb_device.validate_soc(soc, provider)
    ethernet.validate_soc(soc, provider)
    timer_advanced.validate_soc(soc, provider)
    secondary_controllers.validate_soc(soc, provider)
    from tools.configure import coupled_io
    coupled_io.validate_soc(soc, provider)
    if not isinstance(soc["clock_profiles"], dict) or not soc["clock_profiles"]:
        fail("Clock profiles are required")
    for name, profile in soc["clock_profiles"].items():
        identity(name, "clock profile")
        provider.normalize_clock(profile)
    validate_clock_profiles(soc, provider)
    return variant


def load_assembly(path, root=ROOT, snapshots=None, *, test_support=False):
    """Normalize one explicit authored input; no validation or format fallback."""
    path = path.resolve()
    snapshots = {} if snapshots is None else snapshots
    if path.suffix == ".toml":
        from tools.configure import authored
        return authored.read(path, snapshots, root.resolve(), fail, obj, integer,
                             text, test_support=test_support)
    fail("Assembly must use authored TOML (.toml)")


def resolve_routes(routes_doc, soc, part, provider, *, controller_profiles=None):
    """Validate reviewed route facts before selecting instances."""
    from tools.configure import gpio_pad_routes
    obj(routes_doc, {"schema_version", "routes"}, {"gpio_pads"}, "routes")
    integer(routes_doc["schema_version"], 1, 1, "routes schema")
    rows = sequence(routes_doc["routes"], "routes")
    generated = (gpio_pad_routes.expand(routes_doc["gpio_pads"], soc, part, provider)
                 if "gpio_pads" in routes_doc else ())
    routes = {}
    for route in (*rows, *generated):
        obj(route, {"id", "variants", "controller", "kind", "pins", "modes",
                    "source"}, {"resources", "dma", "mode_dma", "mode_resources",
                                "clock_profiles", "register_settings",
                                "required_options", "requires", "chip_select_pins"}, "route")
        identity(route["id"], "route id")
        if route["id"] in routes:
            fail(f"Duplicate route id: {route['id']}")
        for field in ("variants", "modes"):
            values = sequence(route[field], f"route {field}")
            unique(values, f"route {field}")
            for value in values:
                text(value, f"route {field}")
        if not route["variants"] or not route["modes"]:
            fail("Route must have exact variants and maintained modes")
        if "requires" in route:
            requirements = route["requires"]
            if not isinstance(requirements, dict) or not requirements:
                fail("Route hardware requirements must be a nonempty object")
            for name, value in requirements.items():
                identity(name, "route hardware option")
                identity(value, "route hardware choice")
        if "required_options" in route:
            contract = CONTROLLER_CONTRACTS.get(route["kind"])
            fields = contract.selected_fields if contract is not None else set()
            options = obj(route["required_options"], set(), fields,
                          "route required options")
            def finite_value(value):
                scalar = (bool, int, str)
                return type(value) in scalar or (
                    type(value) is list and 0 < len(value) <= 16 and
                    all(type(entry) in scalar for entry in value))
            if not options or any(not finite_value(value) for value in options.values()):
                fail("Route required options must name scalars or bounded scalar sequences")
        if "clock_profiles" in route:
            profiles = [text(name, "route clock profile") for name in
                        sequence(route["clock_profiles"], "route clock profiles")]
            unique(profiles, "route clock profiles")
            if not profiles or any(name not in soc["clock_profiles"]
                                   for name in profiles):
                fail(f"Route {route['id']} requires reviewed clock profiles")
        if any(value not in soc["variants"] for value in route["variants"]):
            fail(f"Route {route['id']} has unknown exact variant")
        profiles = ([soc["controllers"]] if not controller_profiles else
                    [controller_profiles[soc["variants"][exact]["device"]]
                     for exact in route["variants"]])
        controllers = []
        for profile in profiles:
            controller = profile.get(route["controller"])
            modes = (None if controller is None else
                     controller["modes"] if controller["kind"] == route["kind"] else
                     controller.get("interfaces", {}).get(route["kind"]))
            if modes is None:
                fail(f"Route {route['id']} does not match a maintained controller")
            if not set(route["modes"]).issubset(modes):
                fail(f"Route {route['id']} advertises unsupported modes")
            controllers.append(controller)
        for dma in sequence(route.get("dma", []), "DMA route"):
            provider.dma_irq(text(dma, "DMA route resource"))
        mode_dma = obj(route.get("mode_dma", {}), set(), set(route["modes"]),
                       "mode-specific DMA resources")
        for mode, resources in mode_dma.items():
            if not mode_traits(route["kind"], mode).dma:
                fail("Mode-specific DMA resources require a DMA execution mode")
            resources = sequence(resources, "mode-specific DMA resources")
            if not resources:
                fail("Mode-specific DMA resources must not be empty")
            unique(resources, "mode-specific DMA resources")
            for dma in resources:
                provider.dma_irq(text(dma, "mode-specific DMA resource"))
        for resource in sequence(route.get("resources", []), "route resources"):
            validate_resource_fact(resource, provider, "route resource")
        resource_graph.validate_register_settings(route.get("register_settings", {}))
        mode_resources = obj(route.get("mode_resources", {}), set(), set(route["modes"]),
                             "mode-specific resources")
        for mode, resources in mode_resources.items():
            if mode not in route["modes"]:
                fail("Mode-specific resource has no maintained route mode")
            for resource in sequence(resources, "mode-specific resources"):
                validate_resource_fact(resource, provider,
                                       "mode-specific resource")
        pins = sequence(route["pins"], "route pins")
        unique([pin.get("pin") for pin in pins], "route pins")
        for pin in pins:
            obj(pin, {"pin", "function"} | provider.PINMUX_POLICY.pin_fields,
                (), "route pin")
            resource_graph.identifier(pin["pin"], "pin identity")
            pads = getattr(provider, "PAD_FACTS", {})
            if pin["pin"] not in pads:
                fail(f"Pin lacks declared coordinates: {pin['pin']}")
            if any(pin["pin"] not in item["pins"] for item in controllers):
                fail(f"Route pin not permitted by controller: {pin['pin']}")
            for exact in route["variants"]:
                available = soc["variants"][exact].get("pins")
                if available is not None and pin["pin"] not in available:
                    fail(f"Pin {pin['pin']} does not exist on {exact}")
            provider.PINMUX_POLICY.alternate(pin, "pin AF selector")
            text(pin["function"], "pin function")
        if "chip_select_pins" in route:
            cs_pins = sequence(route["chip_select_pins"], "SPI chip-select pins")
            if route["kind"] != "spi" or not cs_pins:
                fail("Only SPI routes can declare reviewed chip-select pins")
            for cs in cs_pins:
                resource_graph.identifier(cs, "SPI chip-select pin")
                if any(cs not in soc["variants"][part].get("pins", ())
                       for part in route["variants"]) or any(cs == pad["pin"] for pad in pins):
                    fail("SPI chip-select must be a separate bonded pad on every route variant")
            unique(cs_pins, "SPI chip-select pins")
        text(route["source"], "route source")
        routes[route["id"]] = route
    return routes


def validate_board_declaration(board):
    """Validate one Board declaration before SoC or execution selection."""
    board = obj(board,
                {"schema_version", "id", "soc", "soc_family", "source_revision",
                 "physical_pcb_revision", "clocks", "bindings",
                 "reserved_resources", "unknowns", "provenance"},
                {"inputs", "hardware_options", "backend_support"}, "Board")
    integer(board["schema_version"], 1, 1, "Board schema")
    identity(board["id"], "Board id")
    backends = sequence(board.get("backend_support", []), "Board backend support")
    if (any(not isinstance(name, str) or name not in
            {"baremetal", "native", "freertos", "threadx"} for name in backends) or
            len(set(backends)) != len(backends)):
        fail("Board backend support: unknown or duplicate backend names")
    return board


def validate_board_context(board):
    """Validate shared provenance and clock facts without choosing a product."""
    text(board["source_revision"], "Board source revision")
    if board["physical_pcb_revision"] is not None:
        text(board["physical_pcb_revision"], "physical PCB revision")
    clocks.validate_board(board["clocks"])
    for value in sequence(board["unknowns"], "unknowns"):
        text(value, "unknown condition")
    for value in sequence(board["provenance"], "provenance"):
        if isinstance(value, str):
            text(value, "provenance")
        else:
            obj(value, {"scope"}, {"url", "repository", "tree", "led_header_blob",
                "led_source_blob", "clock_source_blob", "uart_source_blob",
                "file", "sha256", "pages", "components", "nets"}, "provenance")
            document = board_hardware.validate_provenance(value)
            if not ("url" in value or "repository" in value or document):
                fail("Provenance requires URL, repository or document identity")
            for key, field in value.items():
                if key in {"pages", "components", "nets"}:
                    continue
                text(field, "provenance " + key)
                if key == "tree" or key.endswith("_blob"):
                    if not re.fullmatch(r"[0-9a-f]{40}", field):
                        fail("Provenance Git identity must be exact SHA-1")
    return board_hardware.options(board)


def resolve_bindings(board, routes, part, hardware=None, *, pad_facts=None):
    """Validate Board electrical bindings and materialize safe masks."""
    bindings = {}
    for binding in sequence(board["bindings"], "Board bindings"):
        obj(binding, {"id", "controller", "route"},
            {"initial", "mask", "supply_mv", "pin_states", "requires",
             "electrical"}, "binding")
        board_hardware.validate_binding(binding, hardware)
        identity(binding["id"], "binding id")
        if binding["id"] in bindings:
            fail(f"Duplicate Board binding: {binding['id']}")
        route = routes.get(binding["route"])
        if not route or part not in route["variants"] or route["controller"] != binding["controller"]:
            fail(f"Board binding {binding['id']} has no reviewed exact-part route")
        for option, value in route.get("requires", {}).items():
            if binding.get("requires", {}).get(option) != value:
                fail(f"Board binding {binding['id']} must require Board hardware "
                     f"{option} = {value}")
        if "supply_mv" in binding:
            if route["kind"] not in {"flash", "adc", "pwm_adc", "adc_group"}:
                fail("Supply voltage belongs to a Flash or ADC binding")
            integer(binding["supply_mv"], 1, 5000, "Supply millivolts")
        if "initial" in binding:
            integer(binding["initial"], 0, UINT32_MAX, "GPIO initial")
        actual_mask = 0
        for pin in route["pins"]:
            if pad_facts is None or pin["pin"] not in pad_facts:
                fail("Board pin lacks declared coordinates: " + pin["pin"])
            actual_mask |= 1 << pad_facts[pin["pin"]]["number"]
        if "mask" in binding:
            integer(binding["mask"], 1, UINT32_MAX, "GPIO mask")
            if binding["mask"] != actual_mask:
                fail(f"GPIO binding {binding['id']} mask differs from its reviewed pins")
        if (route["kind"] == "gpio" or "mask" in binding) and (
                binding.get("initial", 0) & ~actual_mask):
            fail(f"GPIO initial sets unauthorized bits: {binding['id']}")
        if route["kind"] == "gpio":
            binding = {**binding, "mask": actual_mask}
        electrical = gpio_electrical.validate_binding(binding, route, actual_mask)
        if electrical is not None:
            binding = {**binding, "electrical": electrical}
        from tools.configure import pin_states
        resolved_states = pin_states.validate_binding(binding, route["kind"], actual_mask)
        if resolved_states is not None:
            binding = {**binding, "pin_state_resolution": resolved_states}
        bindings[binding["id"]] = binding
    return bindings


def bind_input_identities(inputs, root, snapshots, input_paths, context=None):
    """Seal authored/fact input bytes and their navigation atomically."""
    records = []
    for path in sorted(set(inputs), key=lambda value: value.as_posix()):
        external = context is not None and context.external
        if external and path in context.inputs:
            label = ("soc-package/" + context.identity["id"] + "/" +
                     path.relative_to(context.directory).as_posix())
        else:
            label = (path.relative_to(root).as_posix() if path.is_relative_to(root)
                     else "external/" + path.name)
        contents = snapshots[path] if path in snapshots else path.read_bytes()
        expected = hashlib.sha256(contents).hexdigest()
        if (context is not None and context.package is not None and
                path == context.package.manifest_path and
                expected != context.package.manifest_sha256):
            fail("Manifest changed during configuration resolution")
        if (context is not None and context.package is not None and
                path == context.package.fact("soc") and
                expected != context.package.source_fact_sha256):
            fail("Source fact changed after package metadata loading")
        if external:
            declared = dict(context.input_digests).get(path)
            if declared is not None and declared != expected:
                fail("SoC package input changed during resolution: " + label)
        if file_digest(path) != expected:
            fail(f"Input changed during resolution: {label}")
        records.append({"path": label, "sha256": expected})
        if input_paths is not None:
            input_paths[label] = str(path)
    if len({record["path"] for record in records}) != len(records):
        fail("Declared input identity labels collide")
    return sorted(records, key=lambda record: record["path"])


def resolve_components(assembly, *, choices=COMPONENTS):
    """Validate component intent; CMake chooses its source targets."""
    components = sequence(list(assembly.components) if
                          isinstance(assembly.components, tuple) else
                          assembly.components, "components")
    for component in components:
        text(component, "component")
    unique(components, "components")
    for component in components:
        if component not in choices:
            fail(f"Unknown maintained component: {component}")
    if any(device["driver"] == "bmp280" for device in assembly.devices):
        if "bmp280-spi" not in components:
            fail("BMP280 SPI device requires the maintained bmp280-spi component")
    return components



def board_directory(path):
    """Accept explicit private paths, rejecting symlinks before normalization."""
    path = Path(path).absolute()
    if any(item.is_symlink() for item in (path, *path.parents)):
        fail("Board package must not follow a symlink")
    if not path.is_dir():
        fail(f"Board package must be a directory: {path}")
    return path.resolve()


@dataclass(frozen=True)
class _MemoryResolution:
    """Typed budgets and immutable physical domains from one memory decision."""
    budget: MemoryBudgetIR
    default_ram: Mapping
    regions: tuple[Mapping, ...]


@dataclass(frozen=True)
class _FlashLayoutResolution:
    """One selected image and its optional authored input identity."""
    layout: "FlashRegionIR"
    input_path: Path | None


@dataclass(frozen=True)
class _SourceResolution:
    """Locked sources and additional files consumed by dependency admission."""
    dependencies: tuple[Mapping, ...]
    inputs: tuple[Path, ...]


def _resolve_memory(assembly, variant, provider, part):
    """Admit budgets and optional domains against exact physical capacity."""
    from tools.configure.ir import MemoryRegionBudgetIR, freeze, thaw
    budgets = obj(thaw(assembly.memory_budgets), {"main_stack_bytes"},
                  {"flash_load_bytes", "static_ram_bytes", "libc_heap_bytes",
                   "image_prefix_bytes", "image_suffix_bytes", "regions"},
                  "memory budgets")
    for name, value in budgets.items():
        if name == "regions":
            continue
        integer(value, 0 if name in {"libc_heap_bytes", "image_prefix_bytes",
                                     "image_suffix_bytes"} else 1,
                UINT32_MAX, context=name)
    if budgets["main_stack_bytes"] % 8:
        fail("Main stack must have 8-byte alignment")
    ram = next(region for region in variant["memory"] if region["linker"])
    if budgets["main_stack_bytes"] + budgets.get("libc_heap_bytes", 0) >= ram["size"]:
        fail("Reserved stack/heap exhaust default RAM")
    if budgets.get("static_ram_bytes", ram["size"]) > ram["size"]:
        fail("Static RAM budget exceeds physical linker domain")
    if budgets.get("flash_load_bytes", variant["flash"]["size"]) > variant["flash"]["size"]:
        fail("Flash budget exceeds exact physical density")
    external = getattr(provider, "EXTERNAL_MEMORY", None)
    deferred = (external.defer_budget(assembly, budgets, part)
                if external is not None else ())
    placement_budgets = ({**budgets, "regions": {
        name: value for name, value in budgets.get("regions", {}).items()
        if name not in deferred}} if deferred else budgets)
    selected_memory = memory_regions.select(
        variant["memory"], placement_budgets,
        frozenset(item["id"] for item in variant["memory"] if not item["linker"]),
        obj=obj, integer=integer, fail=fail)
    memory_budget = MemoryBudgetIR(
        budgets["main_stack_bytes"], budgets.get("libc_heap_bytes", 0),
        budgets.get("static_ram_bytes"), budgets.get("flash_load_bytes"),
        tuple(MemoryRegionBudgetIR(name, item["limit_bytes"])
              for name, item in sorted(budgets.get("regions", {}).items())),
        budgets.get("image_prefix_bytes", 0), budgets.get("image_suffix_bytes", 0))
    return _MemoryResolution(memory_budget, freeze(ram),
                             freeze(selected_memory))


def _resolve_flash_layout(layout_name, assembly_directory, physical_flash, read,
                          *, offset_alignment=None, vector_symbol=None,
                          memory_budget=None):
    """Select a physical owner and admit its derived executable window."""
    memory_regions.flash_erase_spans(physical_flash)
    code_bytes = physical_flash.get("code_bytes", physical_flash["size"])
    layout = {**physical_flash, "size": code_bytes}
    layout_path = None
    if layout_name is not None:
        layout_path = (assembly_directory / text(layout_name, "layout path")).resolve()
        layout_doc = obj(read(layout_path), {"schema_version", "regions"}, (), "layout")
        integer(layout_doc["schema_version"], 1, 1, "layout schema")
        spans = []
        region_ids = []
        images = []
        for region in sequence(layout_doc["regions"], "layout regions"):
            obj(region, {"id", "origin", "size", "kind"}, (), "layout region")
            identity(region["id"], "region ID")
            region_ids.append(region["id"])
            start, end = address_range(region["origin"], region["size"], "region")
            if not all(memory_regions.flash_erase_boundary(physical_flash, value)
                       for value in (start, end)):
                fail("Flash region is not on exact erase boundaries")
            resource_graph.reserve_bytes(spans, "flash", region["id"], layout_name,
                                         (start, end), "Flash layout overlap")
            if region["kind"] not in {"image", "data"}:
                fail("Unknown Flash region kind")
            if region["kind"] == "image":
                if end > physical_flash["origin"] + code_bytes:
                    fail("Image region exceeds physical code Flash area")
                images.append(region)
        if len(images) != 1:
            fail("Flash layout requires exactly one image region")
        unique(region_ids, "Flash region IDs")
        layout = {**physical_flash, **images[0]}
    owner = FlashRegionIR(layout["origin"], layout["size"],
                          layout.get("id"), layout.get("kind"))
    prefix = memory_budget.image_prefix_bytes if memory_budget else 0
    suffix = memory_budget.image_suffix_bytes if memory_budget else 0
    if prefix + suffix >= owner.size:
        fail("Image reservations exhaust the selected physical Flash owner")
    if owner.origin != physical_flash["origin"] or prefix or suffix:
        if (offset_alignment is None or
                not isinstance(vector_symbol, str) or not vector_symbol):
            fail("Image offset or reservation requires an explicitly reviewed SoC startup")
        integer(offset_alignment, 128, context="image vector alignment")
        if (offset_alignment & (offset_alignment - 1) or
                (owner.origin + prefix) % offset_alignment):
            fail("Image vector base differs from the reviewed alignment")
        if owner.size - prefix - suffix < 8:
            fail("Image reservations leave no complete reset vector")
    if (memory_budget and memory_budget.flash_load_limit_bytes is not None and
            memory_budget.flash_load_limit_bytes > owner.size - prefix - suffix):
        fail("Flash budget exceeds the selected executable image window")
    return _FlashLayoutResolution(owner, layout_path)


def _resolve_source_dependencies(soc, provider, family, root, backend, read,
                                 source_dependency, context=None):
    """Resolve exact selected Git/archive pins without selecting source targets."""
    from tools.configure.ir import freeze
    inputs = []
    source_dependencies = []
    selected = (context.descriptor if context is not None else
                descriptor.maintained(family))
    if "source_lock" in soc:
        lock = soc["source_lock"]
        if isinstance(lock, str):
            if lock != getattr(provider, "SOURCE_IMPORT_LOCK", None):
                fail("SoC source import lock differs from maintained provider")
            imported = imported_dependency_identity(root, lock, read)
            source_dependencies.append(imported)
            lock_path = contained_file(root, lock)
            lock_data = read(lock_path)
            inputs.append(lock_path)
            inputs.extend(lock_path.parent / row["path"] for row in lock_data["files"])
            supplier = None
            if context is not None and context.package and "device_catalog" in context.package.facts:
                catalog = read(context.package.fact("device_catalog"))
                supplier = catalog["sdk"]
                archive_dir = supplier["directory"]
                if (imported["path"] != archive_dir or
                        imported["lock_sha256"] != supplier.get("source_lock_sha256") or
                        dict(selected.git_dependencies).get(supplier["core_dependency"]) !=
                        supplier["core_directory"]):
                    fail("Device catalog source identity differs from selected archive or Core")
                validate_archive_members(catalog, lock_data)
            # A reviewed archive may consume separately pinned CMSIS inputs.
            # Its original archive identity cannot stand in for those bytes.
            for alias, path in selected.git_dependencies:
                expected = (supplier["core_commit"] if supplier is not None and
                            alias == supplier["core_dependency"] else None)
                source_dependencies.append(source_dependency(path, expected))
        else:
            dependencies = selected.git_dependencies
            if not dependencies:
                fail("SoC has no maintained Git source dependency contract")
            obj(lock, {key for key, _ in dependencies}, (), "SoC source lock")
            if any(not isinstance(value, str) or not re.fullmatch(r"[0-9a-f]{40}", value)
                   for value in lock.values()):
                fail("SDK Git dependencies require exact commit identities")
            for key, path in dependencies:
                source_dependencies.append(source_dependency(path, lock[key]))
    if backend == "freertos":
        source_dependencies.append(source_dependency("ext/freertos"))
    elif backend == "threadx":
        source_dependencies.append(source_dependency("ext/threadx"))
    manifest = root / sdk.MANIFEST
    if manifest.is_file():
        inputs.append(manifest)
    return _SourceResolution(freeze(source_dependencies), tuple(inputs))


@dataclass(frozen=True)
class _CatalogFacts:
    """Local normalization only; final admission freezes the whole fact owner."""

    soc: Mapping
    device: VendorDeviceProfile
    controller_profiles: Mapping


@dataclass(frozen=True)
class DeviceFacts:
    """One immutable host fact owner; the complete index is never firmware IR."""

    soc: Mapping
    device: device_view.DeviceView
    controller_profiles: Mapping
    irq_bindings: Mapping
    provider: object


def catalog_soc_facts(soc, part, catalog):
    """Derive one part's compile and IRQ facts without reading vendor sources."""
    devices = vendor_device_catalog(catalog)
    if "irq" in soc:
        fail("Catalog-backed SoC cannot repeat IRQ facts")
    if "clock_policy" in soc:
        fail("Catalog-backed SoC cannot repeat selected clock policy")
    variants = soc.get("variants")
    if not isinstance(variants, Mapping) or part not in variants:
        fail(f"Unmaintained exact part: {part}")
    for exact, physical in variants.items():
        if not isinstance(physical, Mapping):
            fail("Physical variant requires device catalog ID")
        selected_id = identity(physical.get("device"), "device catalog ID")
        if selected_id not in devices:
            fail(f"Unknown device catalog ID: {selected_id}")
        profile = soc.get("device_profiles", {}).get(selected_id, {})
        prefix = profile.get("part_prefix")
        if prefix is not None and (not isinstance(prefix, str) or not prefix or
                                   not exact.startswith(prefix)):
            fail("Exact part device selector differs from its declared identity")
    selected = devices[variants[part]["device"]]
    lock, sdk = soc.get("source_lock"), catalog["sdk"]
    if "source_lock_sha256" in sdk:
        if lock != sdk["directory"] + "/source.lock.json":
            fail("Device catalog source identity differs from SoC source lock")
    elif (not isinstance(lock, Mapping) or
            sdk["commit"] != lock.get(sdk["dependency"]) or
            sdk["core_commit"] != lock.get(sdk["core_dependency"])):
        fail("Device catalog source identity differs from SoC source lock")
    # These local derived facts are not another authored IRQ authority.
    profiles = device_view.controller_profiles(soc)
    normalized = {key: value for key, value in soc.items()
                  if key not in {"device_profiles", "controller_groups"}}
    for name, controllers in profiles.items():
        device = devices[name]
        device_view.validate_controller_irqs(controllers, device.irq_bindings)
        profile = soc["device_profiles"][name]
        if "cpu_features" in profile:
            features = obj(profile["cpu_features"], {"mpu_version", "mpu_regions"},
                           (), "Device CPU features")
            common = obj(soc.get("cpu"), cpu_profiles.CPU_FIELDS,
                         cpu_profiles.CPU_OPTIONAL_FIELDS, "CPU facts")
            if bool(features["mpu_version"]) != bool(features["mpu_regions"]):
                fail("Device MPU version and region count must describe one capability")
            cpu = {**common, **features}
            irq = {"priority_bits": device.priority_bits,
                   "external_count": device.external_irq_count}
            cpu_profiles.resolve(cpu, irq, "baremetal")
            if name == selected.identifier:
                normalized["cpu"] = cpu
    controllers = profiles[selected.identifier]
    profile = soc["device_profiles"][selected.identifier]
    if "can_domain" in profile:
        normalized["can_domain"] = profile["can_domain"]
    elif not any(item["kind"] == "can" and "classic-irq" in item["modes"]
                 for item in controllers.values()):
        normalized.pop("can_domain", None)
    normalized.update(controllers=controllers,
                      clock_policy=profile["clock_policy"],
                      irq={"priority_bits": selected.priority_bits,
                           "external_count": selected.external_irq_count})
    return _CatalogFacts(normalized, selected, profiles)


def resolve_device_facts(soc, part, provider, *, catalog=None):
    """Admit facts once for both assembly resolution and read-only queries.

    The normalized JSON leaf exists for the current validation helpers; it is
    not another authored source or a resolved-IR mapping compatibility path.
    """
    catalog_device = None
    profiles = {}
    if catalog is not None:
        normalized = catalog_soc_facts(soc, part, catalog)
        soc, catalog_device = normalized.soc, normalized.device
        profiles = normalized.controller_profiles
    scope = getattr(provider, "for_soc", None)
    if scope is not None:
        provider = scope(soc)
    validate_soc(soc, part, provider, catalog_device=catalog_device)
    vendor_device = (VendorDeviceIR(catalog_device.macro, catalog_device.header,
                                   catalog_device.startup, catalog_device.startup_vector_tail)
                     if catalog_device is not None else None)
    profiles = freeze(profiles)
    if profiles:
        # Freeze each controller leaf once; selected facts reference the index.
        remaining = freeze({key: value for key, value in soc.items()
                            if key != "controllers"})
        soc = MappingProxyType({**remaining,
            "controllers": profiles[soc["variants"][part]["device"]]})
    else:
        soc = freeze(soc)
    return DeviceFacts(soc, device_view.from_validated(soc, part, vendor_device),
                       profiles, catalog_device.irq_bindings
                       if catalog_device is not None else MappingProxyType({}),
                       provider.for_soc(soc) if scope is not None else provider)


@dataclass(frozen=True)
class _PartFacts:
    """Board-independent decisions for one exact part in one selected package."""
    selected: DeviceFacts
    context: integration_package.ProviderContext
    routes: Mapping
    references: Mapping | None
    inputs: tuple[Path, ...]

    def recheck(self, root, read):
        # Rediscover the unique owner and its contained paths on every use.
        # Each fixture still seals these bytes together with its own inputs.
        package = packages.find(root, self.selected.device.family, read=read)
        if (package != self.context.package or
                set(self.inputs) != {path for path, _ in self.context.input_digests}):
            fail("Selected SoC package changed during fixture resolution")
        for path, digest in self.context.input_digests:
            if hashlib.sha256(read.snapshot_bytes(path)).hexdigest() != digest:
                fail("SoC package input changed during fixture resolution: " + str(path))


@dataclass(frozen=True)
class _FactResolution:
    """One selected fact owner, with exact identity derived from Board data."""
    board: Mapping
    soc: Mapping
    routes: Mapping
    bindings: Mapping
    provider: ModuleType
    references: Mapping | None
    inputs: tuple[Path, ...]
    provider_context: integration_package.ProviderContext
    hardware: board_hardware.BoardHardwareIR | None
    device: device_view.DeviceView
    controller_profiles: Mapping

    @property
    def family(self):
        return self.device.family

    @property
    def part(self):
        return self.device.part

    @property
    def variant(self):
        return self.device.physical


def _resolve_part(soc_package, family, part, *, root, assembly_directory, read,
                  test_support, snapshots, allow_legacy_provider):
    context = integration_package.select(
        soc_package, family=family, root=root,
        assembly_directory=assembly_directory, test_support=test_support, read=read,
        allow_legacy_provider=allow_legacy_provider)
    if context.package is not None:
        context = replace(context, binding_policy=context.provider.binding_policy,
                          domain_policies=context.provider.domain_policies)
    provider = context.provider
    soc_dir = context.source_directory
    source_owner = root / ("tests/support/native" if family == "native" and
                           test_support else "soc")
    if (not context.external and (soc_dir.is_symlink() or
            not soc_dir.resolve().is_relative_to(source_owner))):
        fail("SoC package escapes owned source")
    fact_paths = (context.package.facts if context.package is not None else
                  {"soc": "soc.json", "routes": "routes.json"})
    soc_path = contained_file(soc_dir, fact_paths["soc"])
    routes_path = contained_file(soc_dir, fact_paths["routes"])
    soc = (packages.read_soc(context.package, read=read)
           if context.package is not None else read(soc_path))
    routes_doc = read(routes_path)
    catalog_path = None
    catalog = None
    catalog_name = (fact_paths.get("device_catalog") if context.package is not None
                    else context.descriptor.device_catalog)
    if catalog_name is not None:
        catalog_path = contained_file(soc_dir, catalog_name)
        catalog = read(catalog_path)
    cached_facts = getattr(provider, "FACT_SHA256", {})
    for key, expected in cached_facts.items():
        if context.package is None or key not in context.package.facts:
            fail("Hardware fact identity requires its declared package input")
        path = context.package.fact(key)
        read(path)
        contents = (snapshots[path] if snapshots is not None else path.read_bytes())
        if hashlib.sha256(contents).hexdigest() != expected:
            fail("Hardware source fact identity changed after provider loading: " + str(path))
    if (context.external and context.package is None and "source_lock" in soc):
        fail("External SDK sources must be bound by package inputs; "
             "Nexus source_lock belongs to internal integrations")
    selected = resolve_device_facts(soc, part, provider, catalog=catalog)
    provider = selected.provider
    context = replace(context, provider=provider)
    if context.binding_policy is not None:
        context = replace(context, binding_policy=context.binding_policy.with_irq_bindings(
            selected.irq_bindings, selected.soc["controllers"]))
    soc, device = selected.soc, selected.device
    reference_path = None
    references = None
    if context.package is not None:
        reference_path = (context.package.fact("references")
                          if "references" in context.package.facts else None)
        references = fact_references.read_package(context.package, soc["variants"],
                                                  provider, read=read)
    if references is not None:
        review = fact_references.select_review(references,
                                               device.physical["device"])
        fact_references.admit_clock_policy(review, device.clock_policy,
            profiles=provider.REFERENCE_PROFILES)
    if soc["id"] != family:
        fail("Board SoC family differs from the package identity")
    routes = resolve_routes(routes_doc, soc, part, provider,
                            controller_profiles=selected.controller_profiles)
    if context.binding_policy is not None:
        for route in routes.values():
            context.binding_policy.validate_route(route)
    inputs = [soc_path, routes_path, *context.inputs]
    if catalog_path is not None:
        inputs.append(catalog_path)
    if reference_path is not None:
        inputs.append(reference_path)
    return _PartFacts(selected, context, freeze(routes), freeze(references), tuple(inputs))


def _resolve_facts(assembly, *, root, assembly_directory, read,
                   test_support=False, snapshots=None, allow_legacy_provider=True,
                   prepared=None) -> _FactResolution:
    """Admit each Board and its actual hardware choices independently."""
    board_name = text(assembly.board_package, "Board package")
    board_dir = board_directory(assembly_directory / board_name)
    board_path = board_dir / "board.json"
    board = validate_board_declaration(read(board_path))
    family = identity(board["soc_family"], "SoC family")
    part = identity(board["soc"], "exact part")
    key = (root, family, part)
    reuse = prepared is not None and assembly.soc_package is None and not test_support
    if reuse and key in prepared:
        facts, policies = prepared[key]
        facts.recheck(root, read)
        dependencies.recheck_policies(policies)
    else:
        with (dependencies.observe_domains() if reuse else nullcontext()) as domains:
            facts = _resolve_part(
                assembly.soc_package, family, part, root=root, read=read,
                assembly_directory=assembly_directory, test_support=test_support,
                snapshots=snapshots, allow_legacy_provider=allow_legacy_provider)
        if (reuse and facts.context.package is not None
                and facts.context.package.scope == "production"):
            prepared[key] = facts, dependencies.policy_versions(domains)
    selected = facts.selected
    hardware = board_hardware.select(validate_board_context(board),
                                     assembly.hardware)
    bindings = resolve_bindings(board, facts.routes, part, hardware,
                                pad_facts=getattr(selected.provider, "PAD_FACTS", None))
    inputs = [board_path, *facts.inputs]
    for name in sequence(board.get("inputs", []), "declared Board inputs"):
        inputs.append(contained_file(board_dir, name))
    return _FactResolution(
        board=freeze(board), soc=selected.soc, routes=facts.routes,
        controller_profiles=selected.controller_profiles,
        bindings=freeze(bindings), provider=selected.provider,
        references=facts.references, inputs=tuple(dict.fromkeys(inputs)),
        provider_context=facts.context, hardware=hardware, device=selected.device)



@dataclass(frozen=True)
class _ExecutionResolution:
    """One admitted CPU, kernel and clock selection before device planning."""

    cpu: cpu_profiles.CpuProfileIR
    kernel: "kernel.ResolvedKernel"
    clock: Mapping
    clock_plan: Mapping | None
    optimization: str


def _resolve_execution(assembly, facts):
    """Admit the execution environment against the selected hardware facts."""
    board, provider = facts.board, facts.provider
    backend = assembly.backend
    if backend not in {"baremetal", "freertos", "native", "threadx"}:
        fail(f"Unsupported OS backend: {backend}")
    host = facts.device.cpu["arch"] == "native"
    if (host and backend not in {"native", "threadx"}) or (
            not host and backend == "native"):
        fail("Native is a host model; its backend cannot qualify MCU execution")
    cpu_profile = cpu_profiles.resolve(facts.device.cpu, facts.device.irq, backend,
                                       enum_abi=provider.ENUM_ABI)
    if backend == "threadx":
        from tools.configure import threadx
        threadx.validate_platform(board, cpu_profile)
    validate_interrupt_profile(cpu_profile, provider)
    if assembly.clock_parameters is not None:
        binding_policy = facts.provider_context.binding_policy
        if (binding_policy is None or
                assembly.clock_profile != binding_policy.custom_clock_profile):
            fail("Clock parameters require the package's explicit custom profile")
        clock = thaw(assembly.clock_parameters)
    else:
        clock = facts.device.clock_profiles.get(assembly.clock_profile)
    if clock is None:
        fail(f"Unknown clock profile: {assembly.clock_profile}")
    clock_plan = provider.clock_plan(assembly.clock_profile, clock)
    clock_policy = getattr(provider, "validate_clock_policy", None)
    if clock_policy is not None:
        clock_policy(facts.device.clock_policy, clock_plan)
    clock = provider.normalize_clock(clock)
    clocks.match_board(clock, board["clocks"])
    kernel_profile = kernel.resolve(assembly.os, cpu_profile, clock["core_hz"])
    if backend == "freertos" and kernel_profile.lowpower_port == "timebase":
        if not provider.TIMEBASE_ALARM:
            fail("Timebase lowpower requires the selected SoC's maintained alarm")
        if clock["core_hz"] < provider.TIMEBASE_MIN_CORE_HZ:
            fail(f"Timebase lowpower requires core_hz >= {provider.TIMEBASE_MIN_CORE_HZ}")
        if kernel_profile.tick_hz > provider.TIMEBASE_MAX_TICK_HZ:
            fail(f"Timebase lowpower requires tick_hz <= {provider.TIMEBASE_MAX_TICK_HZ}")
    cpu_profile = kernel.bind(cpu_profile, kernel_profile)
    optimization = assembly.optimization
    if optimization not in {"O0", "Og", "O2", "Os", "O3", "O2-lto", "Os-lto", "O3-lto"}:
        fail(f"Unsupported optimization profile: {optimization}")
    return _ExecutionResolution(cpu_profile, kernel_profile, freeze(clock),
                                freeze(clock_plan), optimization)


def _resolve_intent(assembly_path, root, read, test_support) -> pipeline.IntentPlan:
    policy_path = contained_file(root, metadata.POLICY)
    catalogue_path = contained_file(root, component_catalog.CATALOG)
    component_entries = component_catalog.parse(read(catalogue_path))
    platform_metadata = metadata.policy_contract(
        read(policy_path), expected_factory_epoch=metadata.FACTORY_ABI_EPOCH)
    assembly = load_assembly(assembly_path, root, read.snapshots,
                             test_support=test_support)
    factory_options = obj(assembly.factory if assembly.factory is not None else {}, (),
                          {"capabilities"}, "factory policy")
    if ("capabilities" in factory_options and
            type(factory_options["capabilities"]) is not bool):
        fail("Factory capabilities must be boolean")
    return pipeline.IntentPlan(
        assembly_path, assembly, FactoryOptions(factory_options.get("capabilities", False)),
        freeze(platform_metadata), component_entries, (assembly_path, policy_path, catalogue_path))


def _resolve_graph(root, intent, facts, execution, memory, read):
    return device_graph.resolve(
        intent.assembly, root=root, soc=facts.soc, board=facts.board, routes=facts.routes,
        bindings=facts.bindings, provider=facts.provider, clock=execution.clock,
        clock_plan=execution.clock_plan, kernel_profile=execution.kernel,
        irq_profile=execution.cpu.irq, memory=memory, read=read,
        snapshots=read.snapshots, board_conditions=facts.hardware,
        binding_policy=facts.provider_context.binding_policy)


def _resolve_layout(root, intent, facts, selected_memory, selected_graph, read):
    assembly, assembly_path = intent.assembly, intent.path
    board, provider, part, variant = facts.board, facts.provider, facts.part, facts.variant
    alignment, vector = (memory_regions.offset_image_contract(provider, part)
                         if not facts.provider_context.external else (None, None))
    selected_layout = _resolve_flash_layout(
        assembly.layout, assembly_path.parent, variant["flash"], read,
        offset_alignment=alignment, vector_symbol=vector,
        memory_budget=selected_memory.budget)
    fixed_scope = getattr(provider, "validate_fixed_clock_scope", None)
    if fixed_scope is not None:
        fixed_scope(assembly, board["id"], part, selected_graph.controllers,
                    selected_layout.layout, variant["flash"]["origin"], selected_memory.budget,
                    package=assembly_path.parent / assembly.board_package, root=root)
    return selected_layout


def _seal_inputs(root, intent, facts, graph, layout, sources, read, input_paths):
    paths = [*intent.inputs, *facts.inputs, *graph.inputs, *sources.inputs]
    if layout.input_path is not None:
        paths.append(layout.input_path)
    return freeze(bind_input_identities(paths, root, read.snapshots, input_paths,
                                        facts.provider_context))


def _seal_configuration(resolved, author_label):
    """Keep the full evidence digest and derive the link contract from the same IR."""
    def digest(value):
        return hashlib.sha256(json.dumps(
            value, sort_keys=True, separators=(",", ":")).encode()).hexdigest()

    projection = resolved.to_dict()
    del projection["configuration_sha256"]
    full = digest(projection)
    projection = effective_projection(resolved)
    # Limits affect admission and diagnostics, not the allocated layout.
    for limit in ("static_ram_bytes", "flash_load_bytes", "regions"):
        projection["memory_budgets"].pop(limit, None)
    image = digest({"image_contract": 3, "author": author_label,
                    "configuration": projection})
    return replace(resolved, configuration_sha256=full, image_sha256=image)


def _resolve(assembly_path, root=ROOT, *, input_paths=None, test_support=False,
             allow_legacy_provider=True, prepared=None):
    """Validate all input facts before producing the sole resolved decision."""
    root = root.resolve()
    snapshots = {}
    verified_sdk = sdk.verify(root, snapshots=snapshots)

    def source_dependency(relative, expected=None):
        return (sdk_dependency_identity(verified_sdk, relative, expected)
                if verified_sdk is not None else
                dependency_identity(root, relative, expected))
    if assembly_path.is_symlink():
        fail("Assembly must not be a symlink")
    read = _SnapshotReader(snapshots)
    assembly_path = assembly_path.resolve()
    intent = _resolve_intent(assembly_path, root, read, test_support)
    assembly = intent.assembly
    facts = _resolve_facts(assembly, root=root, assembly_directory=intent.path.parent,
                           read=read, test_support=test_support, snapshots=snapshots,
                           prepared=prepared if verified_sdk is None else None,
                           allow_legacy_provider=allow_legacy_provider)
    execution = _resolve_execution(assembly, facts)
    memory = _resolve_memory(assembly, facts.variant, facts.provider, facts.part)
    graph = _resolve_graph(root, intent, facts, execution, memory, read)
    target = pipeline.admit_target(root, intent, facts, execution, memory, graph)
    layout = _resolve_layout(root, intent, facts, memory, graph, read)
    sources = _resolve_source_dependencies(
        facts.soc, facts.provider, facts.family, root, assembly.backend,
        read, source_dependency, context=facts.provider_context)
    navigation = {} if input_paths is None else input_paths
    inputs = _seal_inputs(root, intent, facts, graph, layout, sources, read, navigation)
    author = next(row["path"] for row in inputs if navigation[row["path"]] == str(intent.path))
    components = pipeline.admit_components(
        resolve_components(assembly, choices=intent.component_entries), facts, graph)
    # The resolved IR owns these validated values directly. No second assembly
    # record or conversion through a mutable mapping is needed.
    board, variant = facts.board, facts.variant
    resolved = ConfigurationIR(
        board=board["id"], soc_family=facts.family,
        cpu_profile=execution.cpu, kernel=execution.kernel,
        controllers=graph.controllers, devices=graph.devices,
        memory_budget=memory.budget,
        factory=intent.factory,
        can_domain=graph.can_domain,
        resource_plan=graph.resources, trigger_plan=graph.triggers,
        dma_topology=graph.dma,
        clock_plan=target.clock_plan,
        physical_part=PhysicalPartIR(facts.part, variant["package"],
            freeze(variant["flash"]), memory.regions,
            facts.device.vendor_device, freeze(variant.get("capabilities", {}))),
        clock=execution.clock, clock_profile=assembly.clock_profile,
        layout=layout.layout, board_bindings=facts.bindings,
        routes=facts.routes, platform_metadata=intent.platform_metadata,
        inputs=inputs, source_dependencies=sources.dependencies,
        components=components,
        can_controllers=(can.domain_topology(facts.soc)[0]
                         if graph.can_domain is not None else ()),
        optimization=execution.optimization,
        physical_pcb_revision=board["physical_pcb_revision"],
        limitations=tuple(board["unknowns"]) + ("Physical qualification not executed",),
        physical_qualified=False,
        fact_references=facts.references,
        pwm_shared_owners=graph.pwm_shared_owners,
        provider_context=facts.provider_context,
        hardware=facts.hardware, external_memory=target.external_memory,
        power_stage_domains=graph.power_stage_domains)
    resolved = resolved.with_integrations()
    if assembly.power is not None:
        from tools.configure import runtime_power
        runtime = runtime_power.resolve(thaw(assembly.power), resolved)
        resolved = replace(resolved, runtime_power=RuntimePowerIR(
            runtime.mode, tuple(runtime.controllers)))
    return _seal_configuration(resolved, author)


normalize_resource = resource_graph.normalize_resource


def _checked_ir(assembly_path, root, **options):
    try:
        return _resolve(assembly_path, root, **options)
    except ValueError as error:
        details = error.details if isinstance(error, ConfigurationError) else {}
        raise ConfigurationError(f"{assembly_path}: {error}", **details) from error


def resolve_ir(assembly_path, root=ROOT, *, input_paths=None,
               test_support=False, allow_legacy_provider=True):
    """Resolve immutable IR; artifact verification disables legacy host code."""
    return _checked_ir(assembly_path, root, input_paths=input_paths,
                       test_support=test_support, allow_legacy_provider=allow_legacy_provider)


def resolve_fixtures(assembly_paths, root=ROOT):
    """Share only verified built-in part facts for this production scan."""
    prepared = {}
    for path in assembly_paths:
        yield path, _checked_ir(path, root, prepared=prepared)


def generate(result, output):
    """Keep the generation entry point independent of bundle publication."""
    from tools.configure.generation.emission import emit_bundle
    return emit_bundle(result, output)


def protected_inputs(assembly, root, *, test_support=False):
    """Read only path selectors before withdrawing an owned public bundle.

    Malformed authored bytes still invalidate previous output. This preflight
    makes no selection decisions and never replaces normal strict resolution.
    """
    assembly = Path(assembly).absolute()
    paths = [assembly, root.resolve(), ROOT, root / metadata.POLICY]
    try:
        content = assembly.read_text(encoding="utf-8")
        raw = tomllib.loads(content) if assembly.suffix == ".toml" else {}
    except (OSError, ValueError):
        return paths
    if not isinstance(raw, dict):
        return paths
    package = raw.get("board_package")
    soc_package = raw.get("soc_package")
    if isinstance(soc_package, str):
        paths.append(assembly.parent / soc_package)
    if isinstance(raw.get("board"), str):
        from tools.configure import authored
        try:
            package = str(authored.builtin_board_directory(
                root, raw["board"], fail, test_support=test_support))
        except ConfigurationError:
            return paths
    if isinstance(package, str):
        # Internal hardware is already protected by the entire soc tree
        # (and the Native tree when enabled). External SoC directories came
        # directly from the authored selector above. Do not resolve hardware
        # twice just to protect paths before withdrawing an old bundle.
        paths.append((assembly.parent / package).resolve())
    if isinstance(raw.get("layout"), str):
        paths.append(assembly.parent / raw["layout"])
    return paths


def configure(assembly, output, root=ROOT, *, test_support=False):
    inputs = protected_inputs(assembly, root, test_support=test_support)
    packages = [root / name for name in (
        "soc", "drivers", "boards", "dependencies", "vendors", "ext")]
    if test_support:
        packages.extend((root / "tests/support/native",
                         ROOT / "tests/support/native"))
    packages.extend(ROOT / name for name in (
        "soc", "drivers", "tools/configure", "tools/maintenance", "tools/nexus_tooling", "scripts"))
    packages.extend(path for path in inputs if Path(path).is_dir() and
                    Path(path).resolve() not in {root.resolve(), ROOT.resolve()})
    with bundle.transaction(output, ".nexus-config-bundle",
                            inputs=inputs, packages=packages, fail=fail) as temporary:
        initial_code_paths, initial_code_identity = dependencies.snapshot(
            mode="platform", sdk=sdk.installed(root),
            family=dependencies.family_hint(assembly, root, test_support=test_support),
            test_support=test_support)
        input_paths = {}
        with dependencies.observe_domains() as domains:
            result = resolve_ir(assembly, root, input_paths=input_paths,
                                test_support=test_support)
        dependencies.verify(initial_code_paths, initial_code_identity)
        code_paths, code_identity = dependencies.selected(
            initial_code_paths, initial_code_identity, family=result.soc_family,
            context=result.provider_context, backend=result.backend,
            source_dependencies=result.source_dependencies, domains=domains)
        generate(result, temporary)
        (temporary / "input_paths.json").write_text(
            json.dumps(input_paths, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        dependencies.emit(temporary, code_paths, code_identity)
        # Publish only if every snapshotted authored or package input still
        # matches the resolved identity, including compatibility metadata.
        for record in result.inputs:
            if file_digest(Path(input_paths[record["path"]])) != record["sha256"]:
                fail(f"Input changed during generation: {record['path']}")
        dependencies.verify(initial_code_paths, initial_code_identity)
    return result.to_dict()


def main(argv=None):
    """Run the developer CLI; resolution and emission remain independent."""
    from tools.configure.experience import run
    return run(sys.modules[__name__], argv)


if __name__ == "__main__":
    raise SystemExit(main())
