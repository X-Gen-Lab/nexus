"""Explicit configuration-code inputs, distinct from the CMake source graph."""
from contextlib import contextmanager
from contextvars import ContextVar
import hashlib
import inspect
import json
from pathlib import Path
import sys
import tomllib


ROOT = Path(__file__).resolve().parents[2]
COMMON = (
    "__init__", "bundle", "dependencies", "sdk", "cpu", "kernel", "metadata",
    "records", "validation",
)
# Candidates are included until an actual resolution has observed the
# corresponding branch, independently of Python's process-wide module cache.
DOMAIN_LEAVES = (
    "domains/pll_mnpq", "policies/adc_group", "policies/capture_audio",
    "policies/external_bus", "policies/gpio_phase", "policies/graphics",
    "policies/parallel_memory", "policies/sdram", "policies/serial_nor",
    "policies/timer_waveform", "policies/sai", "policies/packet",
)
PLATFORM = (
    "contracts", "generation/__init__", "generation/factory", "ir",
    "providers/__init__", "providers/common", "generation/calls",
    "resource_graph", "trigger_graph", "dma_topology", "io_traits",
    "selected_contracts", "enhanced_endpoints", "uart_formats", "stream_profiles",
    "usb_profiles", "usb_pma", "usb_host", "usb_otg",
    "device_graph", "gpio_pad_routes", "pinmux", "policies/bxcan",
    "providers/descriptor", "packages", "package_policy", "generation/static_ir",
    "data_provider", "generation/static_terms", "generation/static_recipe",
    "generation/static_endpoints", "generation/static_fragments",
    "generation/shared_irq", "domain_policies", "domain_bridge", "generation/header_projection",
    "integration_package",
    "configure", "selection", "onboarding", "authored", "generation/bindings", "generation/emission", "experience", "can", "memory",
    "usb_device", "ethernet", "timer_advanced", "secondary_controllers", "coupled_io",
    "coupled_assembly",
    "fact_references", "reference_profiles", "device_view", "clocks", "physical_facts", "gpio_phase",
    "i2c_timing", "i2c_timing_selection", "pin_states", "runtime_power",
    "adc", "dac", "exti", "board_hardware", "hardware_assemblies", "gpio_electrical", "rtc",
    "providers/hardware", "hardware_bindings", "generation/platform_bindings", "startup_memory",
    "i2c_target", "spi_frames", "spi_connections", "uart_wires", "media_schema",
    "domains/__init__", "domains/fixed_channel_dma", "policies/selection",
    "pipeline", *DOMAIN_LEAVES,
)
_observers = ContextVar("configuration_inputs", default=())


@contextmanager
def observe_domains():
    """Track executed policy branches for this resolution and its parents."""
    selected = set()
    token = _observers.set((*_observers.get(), selected))
    try:
        yield selected
    finally:
        _observers.reset(token)


def policy_digest():
    """Bind a leaf at import, including when Python reused timestamp bytecode."""
    frame = inspect.currentframe()
    if frame is None or frame.f_back is None:
        raise ValueError("Cannot identify loaded policy source")
    code = frame.f_back.f_code
    del frame
    source = Path(code.co_filename).read_bytes()
    if code != compile(source, code.co_filename, "exec", dont_inherit=True):
        raise ValueError("Loaded policy bytecode differs from source: " + code.co_filename)
    return hashlib.sha256(source).hexdigest()


def _policy_module(name):
    return sys.modules.get("tools.configure." + name.replace("/", "."))


def _check_policy(name, expected):
    module = _policy_module(name)
    if module is not None and getattr(module, "POLICY_SHA256", None) != expected:
        raise ValueError(f"Loaded policy differs from source: {name}.py; restart Python")


def use_policy(policy):
    """Bind a statically imported class or module at its point of use."""
    module = getattr(policy, "__module__", None) or policy.__name__
    name = module.removeprefix("tools.configure.").replace(".", "/")
    observers = _observers.get()
    if not observers or name not in observers[-1]:
        source = ROOT / "tools/configure" / (name + ".py")
        _check_policy(name, hashlib.sha256(source.read_bytes()).hexdigest())
    for observed in observers:
        observed.add(name)
    return policy


def policy_versions(domains):
    """Bind prepared part facts to the exact policy code used to admit them."""
    versions = []
    for name in sorted(domains):
        digest = getattr(_policy_module(name), "POLICY_SHA256", None)
        if not digest:
            raise ValueError(f"Missing loaded policy identity: {name}.py")
        versions.append((name, digest))
    return tuple(versions)


def recheck_policies(versions):
    """Repeat source checks and propagate the same leaves to active observers."""
    with observe_domains():
        for name, digest in versions:
            module = _policy_module(name)
            if getattr(module, "POLICY_SHA256", None) != digest:
                raise ValueError(f"Loaded policy changed during fixture resolution: {name}.py")
            use_policy(module)


VENDOR_VERIFIER = "tools/nexus_tooling/vendor_source.py"
VENDOR_TOOLS = ("tools/nexus_tooling/__init__.py",
                "tools/nexus_tooling/vendor_import_identity.py", VENDOR_VERIFIER)


SDK = (
    "cmake/package/package_source_sdk.py",
    "tools/configure/providers/__init__.py", "tools/configure/providers/common.py",
    "tools/configure/generation/__init__.py", "tools/configure/generation/calls.py",
    "tools/nexus_tooling/packages/__init__.py",
    "tools/nexus_tooling/packages/suppliers.py",
    "tools/configure/packages.py", "tools/configure/providers/descriptor.py",
    "tools/evidence/common.py", "tools/evidence/identity.py",
    "tools/maintenance/cmsis_device_lock.py",
    "tools/maintenance/coremqtt_lock.py",
    "tools/maintenance/component_lock.py",
    "tools/maintenance/freertos_transport.py",
    "tools/maintenance/lwip_lock.py",
    "tools/maintenance/mbedtls_lock.py",
    "tools/maintenance/mcuboot_lock.py",
    "tools/maintenance/source_checkout.py",
    "tools/maintenance/source_selection.py",
    "tools/maintenance/st_usb_lock.py",
    "tools/maintenance/threadx_lock.py",
    *VENDOR_TOOLS,
)


def input_trees(source_dependencies):
    """The import verifier admits an exact recursive Firmware inventory."""
    return tuple(item["path"] + "/Firmware" for item in source_dependencies
                 if item.get("kind") == "vendor-source-import")


def source_names(mode, family, *, sdk=False, external=False,
                 test_support=False, backend=None, source_dependencies=(), domains=None):
    """Return declared generator inputs for freshness and SDK admission."""
    if mode not in {"platform", "runtime"}:
        raise ValueError("Unknown configuration-code dependency scope")
    names = ["tools/configure/" + name + ".py" for name in COMMON]
    names.append("tools/__init__.py")
    if mode == "platform" or sdk:
        names.extend(("components/catalog.json", "tools/configure/component_catalog.py",
                      "tools/maintenance/source_catalogue.py"))
    # Snapshot unknown selections conservatively. Only the validated resolved
    # backend may narrow the final identity; selection never skips validation.
    if backend not in {"baremetal", "native", "freertos"}:
        names.append("tools/configure/threadx.py")
    if backend not in {"baremetal", "native", "threadx"}:
        names.append("tools/configure/lowpower.py")
    if sdk:
        names.extend(SDK)
    if mode == "runtime":
        names.append("tools/configure/runtime.py")
    else:
        from tools.configure.providers import descriptor
        omitted = set()
        if domains is not None and set(domains).issubset(DOMAIN_LEAVES):
            omitted = set(DOMAIN_LEAVES).difference(domains)
        names.extend("tools/configure/" + name + ".py"
                     for name in PLATFORM if name not in omitted)
        native = family == "native" and test_support
        providers = (() if external or not native else
                     (descriptor.maintained(family, test_support=True),))
        for provider in providers:
            names.extend(provider.configuration_modules)
        # Before resolving, seal the verifier in case a selected package needs
        # it. Only actual imports keep this input in checkout build receipts.
        if source_dependencies is None or input_trees(source_dependencies):
            names.append(VENDOR_VERIFIER)
    return sorted(set(names))


def _identity(mode, records):
    digest = hashlib.sha256(json.dumps(
        records, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
    return {"schema_version": 1, "scope": mode,
            "identity_kind": "configuration-generator-source",
            "sha256": digest, "files": records}


def _packaged_checkers():
    from tools.maintenance.source_catalogue import ALL_DEPENDENCIES
    return tuple("tools/maintenance/" + item.paired_driver_checker + ".py"
                 for item in ALL_DEPENDENCIES if item.paired_driver_checker)


def snapshot(*, mode, family=None, sdk=False, test_support=False, backend=None,
             source_dependencies=None, domains=None):
    """Bind common code and only the explicitly selected legacy adapter."""
    names = source_names(mode, family, sdk=sdk, test_support=test_support,
                         backend=backend, source_dependencies=source_dependencies,
                         domains=domains)
    if sdk:
        names.extend(name for name in _packaged_checkers() if (ROOT / name).is_file())
    paths = {name: str(ROOT / name) for name in sorted(names)}
    records = [{"path": name,
                "sha256": hashlib.sha256(Path(path).read_bytes()).hexdigest()}
               for name, path in paths.items()]
    return paths, _identity(mode, records)


def family_hint(assembly, root, *, test_support=False):
    """Protect legacy code before resolution; never choose hardware or a mode.

    Pure-data packages require only the common engine closure. Resolution still
    validates the exact selectors and their identities independently.
    """
    if not test_support:
        return None
    try:
        path = Path(assembly).resolve()
        value = tomllib.loads(path.read_text(encoding="utf-8"))
        if "soc_package" in value:
            return None
        if "board_package" in value:
            board = path.parent / value["board_package"] / "board.json"
        elif value.get("board") == "native_reference" and test_support:
            board = Path(root) / "tests/support/native/board/board.json"
        else:
            board = Path(root) / "boards" / value["board"] / "board.json"
        family = json.loads(board.read_bytes())["soc_family"]
        from tools.configure import packages
        package = packages.find(root, family)
        if (package is not None and "bindings" in package.facts and
                "software" in json.loads(package.fact("bindings").read_bytes())):
            return None
    except (OSError, ValueError, KeyError, TypeError):
        return None
    return "native" if family == "native" and test_support else None


def selected(paths, identity, *, family=None, context=None, backend=None,
             source_dependencies=(), domains=None):
    """Retain pre-resolution bytes of the resolved scope, never rehash."""
    scope = (None if context is not None and context.package is not None and
             not context.descriptor.configuration_directory else family)
    mode = identity["scope"]
    if context is not None and context.external and context.package is None:
        # Test-only Python providers may import platform policies directly.
        domains = None
    names = source_names(mode, scope, backend=backend, domains=domains,
                         source_dependencies=source_dependencies,
                         sdk="cmake/package/package_source_sdk.py" in paths,
                         external=context is not None and context.external,
                         test_support=(family == "native" and
                                       context is not None and
                                       not context.external))
    if "cmake/package/package_source_sdk.py" in paths:
        names = sorted(set(names).union(name for name in _packaged_checkers() if name in paths))
    records = {record["path"]: record for record in identity["files"]}
    if not set(names).issubset(records):
        raise ValueError("Configuration code dependency closure changed during resolution")
    selected_paths = {name: paths[name] for name in names}
    selected_records = [records[name] for name in names]
    for policy in DOMAIN_LEAVES:
        source = "tools/configure/" + policy + ".py"
        if source in selected_paths:
            _check_policy(policy, records[source]["sha256"])
    if context is not None and context.external:
        for path, digest in context.input_digests:
            if path.suffix == ".py":
                name = "soc-package/" + path.relative_to(context.directory).as_posix()
                selected_paths[name] = str(path)
                selected_records.append({"path": name,
                    "sha256": digest})
    return selected_paths, _identity(mode, selected_records)


def emit(output, paths, identity):
    for name, value in (("configuration_code_paths.json", paths),
                        ("generator-identity.json", identity)):
        (output / name).write_text(
            json.dumps(value, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def verify(paths, identity):
    """Reject an edit during generation; an identity is never a trust bypass."""
    for record in identity["files"]:
        current = hashlib.sha256(Path(paths[record["path"]]).read_bytes()).hexdigest()
        if current != record["sha256"]:
            raise ValueError("Configuration code changed during generation: " +
                             record["path"])
