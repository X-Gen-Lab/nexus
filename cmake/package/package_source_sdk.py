#!/usr/bin/env python3
"""Prepare/verify a relocatable source SDK with fixed dependency provenance.

No compiler or effective build configuration is embedded as a reusable binary
ABI. This package is an unsigned source snapshot, not a promoted release.
"""
import argparse
from dataclasses import dataclass
from functools import cache, cached_property
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
from collections.abc import Mapping
from types import MappingProxyType
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import tomllib

class SDKError(ValueError):
    pass


if __name__ == "__main__":
    sys.dont_write_bytecode = True
SOURCE_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SOURCE_ROOT))
try:
    from tools.maintenance.source_catalogue import (
        children, declared_modules,
        dependency, relative_path, verify_alias_identities,
        verify_gitlinks,
    )
    from tools.maintenance import freertos_transport
    from tools.nexus_tooling.packages import suppliers
    from tools.nexus_tooling.vendor_import_identity import reviewed_import, validate_import_record
    from tools.nexus_tooling.vendor_source import verify as verify_vendor_import
    from tools.configure import component_catalog
    from tools.configure.metadata import parse_json, snapshot
    from tools.configure import dependencies as configuration_dependencies
    from tools.configure import packages as source_packages
    from tools.configure.validation import board_reference
except ImportError as error:
    # Missing verifier modules are an incomplete SDK, including after an
    # attacker rehashes the payload map. Never accept a reduced checker graph.
    message = "missing required sources/licenses (source verifier dependencies)"
    if __name__ == "__main__":
        print("Source SDK rejected: " + message, file=sys.stderr)
        raise SystemExit(1) from error
    raise SDKError(message) from error

ROOT_FILES = {"CMakeLists.txt", "LICENSE", "README.md", "AGENTS.md", ".gitmodules",
              ".clang-format", ".editorconfig", ".clang-format-dirs", ".gersemirc"}
ROOT_DIRS = {"arch", "boards", "cmake", "dependencies", "core", "io", "os",
             "components", "drivers", "integrations", "platform", "tools", "scripts", "soc"}
MANIFEST = ".nexus-source-sdk.json"
# The shared configuration engine already owns its verifier and supplier tools.
SDK_TOOL_FILES = (
    'scripts/validation/junit.py',
    'tools/dev/build_lock.py',
    'tools/dev/cache.py',
    'tools/dev/change_paths.py',
    'tools/dev/dependencies.py',
    'tools/dev/dev.py',
    'tools/dev/device.py',
    'tools/dev/fault_decode.py',
    'tools/dev/presets.py',
    'tools/dev/process.py',
    'tools/dev/projects.py',
    'tools/dev/provenance.py',
    'tools/dev/serial.py',
    'tools/dev/timings.py',
    'tools/maintenance/capabilities.py',
    'tools/maintenance/consumer_profiles.py',
    'tools/measurement/artifacts.py',
    'tools/measurement/build_profile.py',
    'tools/measurement/build_resources.py',
    'tools/measurement/elf.py',
    'tools/measurement/resources.py',
    'tools/measurement/retention.py',
    'tools/measurement/workload.c',
)

# Shared ports outside the IDF-owned directories. An IDF application supplies
# its own FreeRTOSConfig, kernel, network stack and startup.
HOSTED_PORT_FILES = (
    # The scalar budget consumer builds this independently of the IDF adapter.
    "components/algorithms/src/crc.c",
    "components/algorithms/include/nexus/algorithms/crc.h",
    "components/protocols/network/include/nexus/network/byte_stream.h",
    "dependencies/environment.lock.json",
    "dependencies/esp-idf.lock.json",
    "dependencies/esp-idf-linux-cp312.txt",
    "dependencies/platform-compatibility.json",
    "dependencies/toolchains.lock.json",
    "os/wait.c",
    "os/freertos/freertos.c",
    "os/freertos/task_runtime.c",
    "os/freertos/include/nexus/os/freertos.h",
    "os/freertos/include/nexus/os/detail/backend_storage.h",
    "os/freertos/private/context.h",
    "os/freertos/private/deadline.h",
)

SDK_VERIFICATION_FILES = (
    'cmake/package/verification/at24c02/CMakeLists.txt',
    'cmake/package/verification/at24c02/application.c',
    'cmake/package/verification/at24c02/application.h',
    'cmake/package/verification/at24c02/main.c',
    'cmake/package/verification/at24c02/main.cpp',
    'cmake/package/verification/at24c02/f103rb.toml',
    'cmake/package/verification/at24c02/f407zg.toml',
    'cmake/package/verification/at24c02/f470zg.toml',
    'cmake/package/verification/at24c02/native.toml',
    'cmake/package/verification/at24c02/native/board.json',
    'cmake/package/verification/foc_control/CMakeLists.txt',
    'cmake/package/verification/foc_control/main.c',
    'cmake/package/verification/foc_control/native.toml',
    'cmake/package/verification/foc_control/f407.toml',
    'cmake/package/verification/motor_control/CMakeLists.txt',
    'cmake/package/verification/motor_control/main.c',
    'cmake/package/verification/motor_control/native.toml',
    'cmake/package/verification/motor_control/f407.toml',
    'cmake/package/verification/common_components/application.c',
    'cmake/package/verification/common_components/application.h',
    'cmake/package/verification/common_components/composition.c',
    'cmake/package/verification/common_components/native.toml',
    'cmake/package/verification/common_components/f407.toml',
    'cmake/package/verification/smart_components/application.c',
    'cmake/package/verification/smart_components/application.h',
    'cmake/package/verification/smart_components/composition.c',
    'cmake/package/verification/smart_components/native.toml',
    'cmake/package/verification/smart_components/f407.toml',
    'cmake/package/verification/common_services/f407.toml',
    'cmake/package/verification/common_services/native.toml',
    'cmake/package/verification/common_services/services.c',
    'cmake/package/verification/device_tmp117/f407.toml',
    'cmake/package/verification/device_tmp117/native.toml',
    'cmake/package/verification/device_tmp117/services.c',
    'cmake/package/verification/image_window/assembly.toml',
    'cmake/package/verification/image_window/layout.json',
    'cmake/package/verification/image_window/main.c',
    'cmake/package/verification/io_evolution/boards/f407zg-eth-frames/board.json',
    'cmake/package/verification/io_evolution/consumers/ethernet-frames.c',
    'cmake/package/verification/io_evolution/consumers/f407-i2s2-slave-tx.c',
    'cmake/package/verification/io_evolution/consumers/native-time-empty.c',
    'cmake/package/verification/io_evolution/consumers/native-time-pair.c',
    'cmake/package/verification/io_evolution/f407zg-eth-frames.toml',
    'cmake/package/verification/io_evolution/native-time-empty.toml',
    'cmake/package/verification/io_evolution/native-time-pair.toml',
    'cmake/package/verification/loaned_rx/application.c',
    'cmake/package/verification/loaned_rx/application.h',
    'cmake/package/verification/loaned_rx/composition.c',
    'cmake/package/verification/loaned_rx/f407.toml',
    'cmake/package/verification/mcuboot_boot/assembly.toml',
    'cmake/package/verification/mcuboot_boot/layout.json',
    'cmake/package/verification/mcuboot_boot/main.c',
    'cmake/package/verification/mcuboot_boot/public_key.c',
    'cmake/package/verification/mcuboot_swap/assembly.toml',
    'cmake/package/verification/mcuboot_swap/layout.json',
    'cmake/package/verification/mcuboot_swap/main.c',
    'cmake/package/verification/mcuboot_control/application.c',
    'cmake/package/verification/mcuboot_control/application.h',
    'cmake/package/verification/mcuboot_control/f407.c',
    'cmake/package/verification/mcuboot_control/f407.toml',
    'cmake/package/verification/mcuboot_control/native.c',
    'cmake/package/verification/mcuboot_control/native.toml',
    'cmake/package/verification/secure_services/f407/application.c',
    'cmake/package/verification/secure_services/f407/application.h',
    'cmake/package/verification/secure_services/f407/assembly.toml',
    'cmake/package/verification/secure_services/f407/composition.c',
    'cmake/package/verification/secure_services/native/application.c',
    'cmake/package/verification/secure_services/native/application.h',
    'cmake/package/verification/secure_services/native/assembly.toml',
    'cmake/package/verification/secure_services/native/composition.c',
    'cmake/package/verification/secure_services/public_ca.h',
    'cmake/package/verification/smbus/board/board.json',
    'cmake/package/verification/smbus/f407.toml',
    'cmake/package/verification/smbus/services.c',
)

HOST_SUPPORT_FILES = (
    'tests/__init__.py',
    'tests/support/__init__.py',
    'tests/support/native/CMakeLists.txt',
    'tests/support/native/README.md',
    'tests/support/native/__init__.py',
    'tests/support/native/assemblies/native-empty.toml',
    'tests/support/native/assemblies/native-gpio.toml',
    'tests/support/native/assemblies/native-spi.toml',
    'tests/support/native/assemblies/native-step-debug.toml',
    'tests/support/native/assemblies/native-uart.toml',
    'tests/support/native/assemblies/native.toml',
    'tests/support/native/board/board.json',
    'tests/support/native/configure/__init__.py',
    'tests/support/native/configure/bindings.py',
    'tests/support/native/configure/contract.py',
    'tests/support/native/configure/emission.py',
    'tests/support/native/descriptor.py',
    'tests/support/native/include/nexus/io/native/model.h',
    'tests/support/native/include/nexus/io/native/rtc_lptim_model.h',
    'tests/support/native/include/nexus/io/native/spi_dma_model.h',
    'tests/support/native/drivers/adc.c',
    'tests/support/native/drivers/chip.c',
    'tests/support/native/drivers/can.c',
    'tests/support/native/drivers/can.h',
    'tests/support/native/drivers/can_access.h',
    'tests/support/native/drivers/ethernet.c',
    'tests/support/native/drivers/ethernet.h',
    'tests/support/native/drivers/ethernet_access.h',
    'tests/support/native/drivers/ethernet_frames.c',
    'tests/support/native/drivers/ethernet_frames.h',
    'tests/support/native/drivers/ethernet_frames_access.h',
    'tests/support/native/drivers/exti.c',
    'tests/support/native/drivers/flash.c',
    'tests/support/native/drivers/gpio.c',
    'tests/support/native/drivers/i2c.c',
    'tests/support/native/drivers/provider.h',
    'tests/support/native/drivers/rtc_lptim.c',
    'tests/support/native/drivers/rtc_lptim_provider.h',
    'tests/support/native/drivers/spi.c',
    'tests/support/native/drivers/spi_async.c',
    'tests/support/native/drivers/spi_dma_provider.h',
    'tests/support/native/drivers/spi_dma_transaction.c',
    'tests/support/native/drivers/stream.c',
    'tests/support/native/drivers/time.c',
    'tests/support/native/drivers/timer.c',
    'tests/support/native/drivers/uart.c',
    'tests/support/native/drivers/uart_word.c',
    'tests/support/native/drivers/uart_word_provider.h',
    'tests/support/native/drivers/usb_device.c',
    'tests/support/native/drivers/usb_device.h',
    'tests/support/native/drivers/usb_device_access.h',
    'tests/support/native/drivers/watchdog.c',
    'tests/support/native/routes.json',
    'tests/support/native/soc.json',
)
IO_EVOLUTION_VERIFICATION_FILES = (
    'cmake/package/verification/io_evolution/boards/f407zg-eth-frames/board.json',
    'cmake/package/verification/io_evolution/consumers/ethernet-frames.c',
    'cmake/package/verification/io_evolution/consumers/f407-i2s2-slave-tx.c',
    'cmake/package/verification/io_evolution/consumers/native-time-empty.c',
    'cmake/package/verification/io_evolution/consumers/native-time-pair.c',
    'cmake/package/verification/io_evolution/f407zg-eth-frames.toml',
    'cmake/package/verification/io_evolution/native-time-empty.toml',
    'cmake/package/verification/io_evolution/native-time-pair.toml',
)


# Host consumption is an explicit SDK feature, not another production SoC.
_HOST_VERIFICATION_FILES = tuple(name for name in SDK_VERIFICATION_FILES
    if name.startswith("cmake/package/verification/") and (
        "/native/" in name or PurePosixPath(name).name.startswith("native")))
HOST_SUPPORT_FILES = tuple(dict.fromkeys((*HOST_SUPPORT_FILES,
                                          *_HOST_VERIFICATION_FILES)))

@dataclass(frozen=True)
class SourceSelection:
    """One input-root selection with frozen package metadata and file receipts."""

    root: Path
    backend: str
    components: tuple
    host_support: bool
    packages: tuple
    inputs: tuple
    semantic_version: str | None
    configuration_files: frozenset
    device_inputs: Mapping
    catalog_core_commits: Mapping
    direct_dependencies: tuple

    @property
    def profile(self):
        return {"backend": self.backend, "components": list(self.components),
                "host_support": self.host_support,
                "packages": [item.id for item in self.packages]}

    @cached_property
    def import_directories(self):
        """Project reviewed roots once from this selection's immutable facts."""
        return tuple(sorted({str(safe_relative(package.import_lock).parent)
                             for package in self.packages
                             if package.import_lock is not None}))

    @cached_property
    def verification_files(self):
        return frozenset(name for package in self.packages
                         for name in package.verification_files)


def _requested_ids(value):
    if (not isinstance(value, (tuple, list)) or not value or
            any(not isinstance(item, str) or
                re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]{0,63}", item) is None
                for item in value) or len(set(value)) != len(value)):
        raise SDKError("SDK packages require explicit unique package IDs")
    return tuple(sorted(value))


def _packages_for_root(root, identifiers, package_records=None):
    """Load defaults directly; explicit discovery occurs only for other IDs."""
    sdk_manifest = root / MANIFEST
    policy_path = root / "dependencies/platform-compatibility.json"
    policy_inputs = []
    semantic_version = None
    installed_scope = package_records is not None or sdk_manifest.is_file()
    if package_records is not None:
        paths = tuple(root / safe_relative(item["manifest"]) for item in package_records)
    elif sdk_manifest.is_file():
        identity = parse_json(sdk_manifest.read_bytes())
        if not isinstance(identity, dict) or "source_exports" not in identity:
            raise SDKError("Missing installed source SDK package declaration")
        exports = identity["source_exports"]
        check_source_exports(exports, identity.get("files_sha256", {}))
        paths = tuple(root / safe_relative(item["manifest"])
                      for item in exports["packages"])
    elif policy_path.is_file():
        raw, receipt = stable_file(root, policy_path.relative_to(root).as_posix())
        from tools.configure.metadata import policy_contract
        policy = policy_contract(parse_json(raw))
        semantic_version = policy["semantic_version"]
        paths = tuple(root / safe_relative(name) for name in
                      policy["source_sdk"]["default_package_manifests"])
        policy_inputs.append((policy_path.relative_to(root).as_posix(), receipt))
    elif identifiers is not None:
        paths = ()
    else:
        raise SDKError("The input root has no default SDK package policy")
    defaults = tuple(source_packages.load(path) for path in paths)
    if len({item.id for item in defaults}) != len(defaults):
        raise SDKError("Duplicate default SDK package ID")
    requested = (_requested_ids(identifiers) if identifiers is not None else
                 _requested_ids([item.id for item in defaults]))
    by_id = {item.id: item for item in defaults}
    if not set(requested).issubset(by_id):
        # A maintained SDK is closed to its recorded packages. A checkout may
        # explicitly select another declared package, without expanding defaults.
        if installed_scope:
            raise SDKError("SDK package is outside the installed source scope")
        by_id = {item.id: item for item in source_packages.discover(root)}
    if not set(requested).issubset(by_id):
        raise SDKError("Unknown selected SDK package ID")
    return tuple(by_id[name] for name in requested), tuple(policy_inputs), semantic_version


def _reference_inputs(root, parts, backend):
    """Bind reference boards and assemblies to the same part and kernel selection."""
    references = {}
    for pattern in ("boards/*/board.json", "tools/configure/assemblies/**/board.json"):
        for path in root.glob(pattern):
            name = path.relative_to(root).as_posix()
            raw, receipt = stable_file(root, name)
            facts = parse_json(raw)
            if (facts["soc_family"], facts["soc"]) in parts:
                references[name] = receipt
    for pattern in ("boards/*/assemblies/*.toml", "tools/configure/assemblies/*.toml"):
        for path in root.glob(pattern):
            relative = path.relative_to(root)
            owner = (relative.parents[1] / "board.json").as_posix()
            local = relative.parts[0] == "boards"
            if local and owner not in references:
                continue
            name = relative.as_posix()
            raw, receipt = stable_file(root, name)
            spec = tomllib.loads(raw.decode("utf-8"))
            if spec["backend"] not in {"baremetal", backend}:
                continue
            try:
                board_id, package = board_reference(spec)
                if board_id is not None:
                    board = f"boards/{board_id}/board.json"
                elif local and package == "..":
                    board = owner
                else:
                    board = (relative.parent / safe_relative(package) / "board.json").as_posix()
            except ValueError as error:
                raise SDKError(f"Invalid SDK Board reference in {name}: {error}") from error
            if board in references and (not local or board == owner):
                references[name] = receipt
    return references


def resolve_selection(root, profile=None, *, backend="baremetal", components=(),
                      host_support=False, packages=None, entries=None,
                      development_fixture=False, package_records=None):
    """Capture one selection; callers pass it through all packaging stages."""
    root = Path(root).absolute()
    if profile is not None:
        if not isinstance(profile, dict) or set(profile) != {
                "backend", "components", "host_support", "packages"}:
            raise SDKError("Source SDK requires its exact dependency selection")
        backend, components = profile["backend"], profile["components"]
        host_support, packages = profile["host_support"], profile["packages"]
    if type(host_support) is not bool:
        raise SDKError("SDK host support requires an explicit boolean")
    if backend == "idf_freertos":
        # The external IDF project owns SDK, SoC selection, kernel and lwIP.
        if (packages not in (None, []) or components or host_support or package_records):
            raise SDKError("Hosted IDF does not accept standalone package or kernel selections")
        from tools.configure.metadata import policy_contract
        name = "dependencies/platform-compatibility.json"
        data, receipt = stable_file(root, name)
        semantic_version = policy_contract(parse_json(data))["semantic_version"]
        chosen, policy_inputs = (), ((name, receipt),)
    else:
        chosen, policy_inputs, semantic_version = _packages_for_root(
            root, packages, package_records)
    from tools.maintenance.source_selection import runtime_selection
    inputs = dict(policy_inputs)
    try:
        catalog = None
        if components:
            raw, inputs[component_catalog.CATALOG] = stable_file(root, component_catalog.CATALOG)
            catalog = component_catalog.parse(parse_json(raw))
        direct_dependencies = tuple(
            item for package in chosen
            for item in runtime_selection(package.family, backend=backend,
                                          components=components, package=package, catalog=catalog))
    except ValueError as error:
        raise SDKError("Invalid source SDK selection: " + str(error)) from error
    parts = set()
    device_inputs = {}
    catalog_core_commits = {}
    for package in chosen:
        paths = [package.manifest_path, package.fact("soc")]
        catalog_path = (package.fact("device_catalog")
                        if "device_catalog" in package.facts else None)
        if catalog_path is not None:
            paths.append(catalog_path)
        for path in paths:
            name = path.relative_to(root).as_posix()
            raw, receipt = stable_file(root, name)
            if path == package.fact("soc"):
                parts.update((package.family, part)
                             for part in parse_json(raw).get("variants", ()))
            if path == catalog_path:
                from tools.configure.providers.common import (
                    validate_archive_members, vendor_device_catalog)
                catalog = parse_json(raw)
                vendor_device_catalog(catalog)
                supplier = catalog["sdk"]
                aliases = dict(package.dependencies)
                if "source_lock_sha256" in supplier:
                    lock = supplier["directory"] + "/source.lock.json"
                    core = aliases.get(supplier["core_dependency"])
                    if (package.import_lock != lock or core is None or
                            dependency(core).path != supplier["core_directory"]):
                        raise SDKError("Device catalog archive differs from its package")
                    lock_data, lock_receipt = stable_file(root, lock)
                    if lock_receipt[0] != supplier["source_lock_sha256"]:
                        raise SDKError("Device catalog source lock digest differs")
                    try:
                        validate_archive_members(catalog, parse_json(lock_data))
                    except ValueError as error:
                        raise SDKError(str(error)) from error
                    inputs[lock] = lock_receipt
                    core_path, commit = supplier["core_directory"], supplier["core_commit"]
                    if catalog_core_commits.setdefault(core_path, commit) != commit:
                        raise SDKError("Conflicting device catalog Core commits")
                    if entries is not None:
                        pin = entries.get(core_path)
                        if pin != ("160000", "commit", commit):
                            raise SDKError("Device catalog Core commit differs from its gitlink")
                else:
                    selected_id = aliases.get(supplier["dependency"])
                    if selected_id is None or dependency(selected_id).path != supplier["directory"]:
                        raise SDKError("Device catalog supplier differs from its package")
                for relative, expected in catalog["inputs"].items():
                    member = supplier["directory"] + "/" + relative
                    if device_inputs.setdefault(member, expected["sha256"]) != expected["sha256"]:
                        raise SDKError("Conflicting device catalogs for " + member)
            if path == package.manifest_path and receipt[0] != package.manifest_sha256:
                raise SDKError("Package manifest changed during selection")
            if path == package.fact("soc") and receipt[0] != package.source_fact_sha256:
                raise SDKError("Package source fact changed during selection")
            if name in inputs and inputs[name] != receipt:
                raise SDKError("Shared package metadata changed during selection")
            inputs[name] = receipt
    references = _reference_inputs(root, parts, backend) if parts else {}
    inputs.update(references)
    if entries is not None and not development_fixture:
        selected_entries = {}
        for name in inputs:
            row = entries.get(name)
            if row is None or row[0] not in {"100644", "100755"} or row[1] != "blob":
                raise SDKError("Package metadata is outside the committed source tree")
            selected_entries[name] = row
        blobs = committed_blobs(root, selected_entries)
        if any(digest(blobs[name]) != receipt[0] for name, receipt in inputs.items()):
            raise SDKError("Package metadata differs from the committed source tree")
    configuration_files = set(CONFIGURATION_FILES).union(references)
    if backend == "idf_freertos":
        configuration_files.update(("tools/esp_idf/generate.py",
                                    "tools/esp_idf/identity.py",
                                    "tools/esp_idf/facts.py",
                                    "tools/esp_idf/emit.py",
                                    "tools/configure/generation/calls.py",
                                    "tools/configure/resource_graph.py",
                                    "tools/configure/bundle.py",
                                    "tools/configure/validation.py"))
    for package in chosen:
        # source_names owns the transition from a selected legacy adapter to
        # a pure-data package. Unknown/data families keep the common closure
        # without loading any maintained provider or enumerating families.
        configuration_files.update(configuration_dependencies.source_names(
            "platform", package.family, sdk=True))
        for _, identifier in package.dependencies:
            checker = dependency(identifier).paired_driver_checker
            if checker is not None:
                configuration_files.add("tools/maintenance/" + checker + ".py")
    selection = SourceSelection(root, backend, tuple(sorted(components)), host_support,
                                chosen, tuple(sorted(inputs.items())), semantic_version,
                                frozenset(configuration_files), MappingProxyType(device_inputs),
                                MappingProxyType(catalog_core_commits), direct_dependencies)
    if profile is not None and selection.profile != profile:
        raise SDKError("Source SDK dependency selection is not canonical")
    return selection


def source_profile(*, backend="baremetal", components=(), host_support=False,
                   packages=None, root=SOURCE_ROOT):
    """Resolve explicit package IDs against this input root's default policy."""
    return resolve_selection(root, backend=backend, components=components,
                             host_support=host_support, packages=packages).profile


def checked_profile(value, *, root=SOURCE_ROOT):
    return resolve_selection(root, value).profile


def _exports(root, closure, selection, *, receipts=None):
    def read(name):
        data, receipt = stable_file(root, name)
        if receipts is not None:
            receipts[name] = receipt
        return data

    return suppliers.project(closure.values(), selection.device_inputs, read)


def _supplier_names(exports, selection):
    names = set(selection.device_inputs)
    for path, export in exports.items():
        names.update(path + "/" + name for name in export.names)
        lock = dependency(path).source_lock
        if lock is not None:
            names.add(lock)
    return names


def dependency_required_files(root, profile, *, selection=None):
    """Resolve the same supplier declaration for preparation and admission."""
    selection = resolve_selection(root, profile) if selection is None else selection
    closure = runtime_dependency_closure(profile, root=root, selection=selection)
    return tuple(sorted(_supplier_names(_exports(root, closure, selection), selection)))


def _required_files(selection, exports, members=()):
    """Project names from the captured locks, never rediscover suppliers."""
    metadata = {name for name, _ in selection.inputs}
    if selection.backend == "idf_freertos":
        metadata.update(HOSTED_PORT_FILES)
    metadata.update(selection.verification_files)
    for package in selection.packages:
        metadata.update(path.relative_to(selection.root).as_posix() for path in package.inputs)
    return tuple(sorted(set(members) | metadata | selection.configuration_files |
                        set(SDK_TOOL_FILES) | ROOT_FILES | _supplier_names(exports, selection) |
                        set(HOST_SUPPORT_FILES if selection.host_support else ())))


def required_files(root, profile=None, *, selection=None):
    """Require the selected root's sources, tool closure and suppliers."""
    root = Path(root).absolute()
    members = ()
    if selection is None:
        selection = resolve_selection(root, profile)
        members = _required_source_members(root, selection=selection)
    closure = runtime_dependency_closure(profile, root=root, selection=selection)
    return _required_files(selection, _exports(root, closure, selection), members)


HEX40 = re.compile(r"[0-9a-f]{40}")
HEX64 = re.compile(r"[0-9a-f]{64}")

def digest(data):
    return hashlib.sha256(data).hexdigest()


def object_pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise SDKError("Duplicate identity key")
        result[key] = value
    return result


def safe_relative(name):
    if not isinstance(name, str):
        raise SDKError("Source paths must be strings")
    path = PurePosixPath(name)
    if (not name or "\\" in name or path.is_absolute() or ".." in path.parts
            or path.as_posix() != name or name == "."):
        raise SDKError("Unsafe source SDK path")
    return path


def _identity(value):
    return (value.st_dev, value.st_ino, value.st_mode, value.st_size,
            value.st_mtime_ns, value.st_ctime_ns)


def filesystem_identity(path):
    return _identity(path.stat())


@dataclass(frozen=True, slots=True)
class _Member:
    """Reuse only lexical paths. Repeat every filesystem check on each pass."""

    name: str
    path: Path
    parents: tuple

    @classmethod
    def prepare(cls, root, name, directories=None):
        parts = safe_relative(name).parts
        key = (os.fspath(root), *parts[:-1])
        parents = directories.get(key) if directories is not None else None
        if parents is None:
            chain = [key[0]]
            for part in key[1:]:
                chain.append(os.path.join(chain[-1], part))
            parents = tuple(chain)
            if directories is not None:
                directories[key] = parents
        return cls(name, Path(parents[-1], parts[-1]), parents)

    def identity(self):
        for parent in self.parents:
            if os.path.islink(parent):
                raise SDKError(f"Source SDK cannot follow symlinks: {self.name}")
        try:
            current = self.path.lstat()
        except FileNotFoundError as error:
            raise SDKError(f"Missing source SDK file: {self.name}") from error
        if stat.S_ISLNK(current.st_mode):
            raise SDKError(f"Source SDK cannot follow symlinks: {self.name}")
        if not stat.S_ISREG(current.st_mode):
            raise SDKError(f"Missing source SDK file: {self.name}")
        return _identity(current)

    def read(self):
        before = self.identity()
        data = self.path.read_bytes()
        after = self.identity()
        if before != after or len(data) != after[3]:
            raise SDKError("Source SDK input changed during read: " + self.name)
        return data, (digest(data), after)


def regular(root, name):
    member = _Member.prepare(root, name)
    member.identity()
    return member.path


def stable_file(root, name):
    """Bind content to one unchanged regular file throughout verification."""
    return _Member.prepare(root, name).read()


def git_environment(*, parent_index=False):
    """Read actual objects; only parent snapshot operations inherit its index."""
    environment = {key: value for key, value in os.environ.items()
                   if not key.startswith("GIT_")}
    environment.update({"GIT_CONFIG_NOSYSTEM": "1",
                        "GIT_CONFIG_GLOBAL": os.devnull,
                        "GIT_OPTIONAL_LOCKS": "0",
                        "GIT_NO_REPLACE_OBJECTS": "1"})
    if parent_index and "GIT_INDEX_FILE" in os.environ:
        environment["GIT_INDEX_FILE"] = os.environ["GIT_INDEX_FILE"]
    return environment


def git(root, *args, parent_index=False, index_file=None):
    environment = git_environment(parent_index=parent_index)
    if index_file is not None:
        environment["GIT_INDEX_FILE"] = str(index_file)
    result = subprocess.run(["git", "-c", "core.fsmonitor=false", "-C",
                             str(root), *args], capture_output=True,
                            env=environment)
    if result.returncode:
        raise SDKError("A complete Git checkout is required: " + result.stderr.decode(errors="replace").strip())
    return result.stdout


def tree_entries(root, revision="HEAD"):
    entries = {}
    for row in git(root, "ls-tree", "-r", "-z", revision).split(b"\0"):
        if not row:
            continue
        meta, name = row.split(b"\t", 1)
        mode, kind, oid = meta.decode().split()
        entries[name.decode()] = (mode, kind, oid)
    return entries


def staged_tree(root):
    """Read the owning index without taking its mandatory write-tree lock."""
    # Resolve hook and linked-worktree indexes through Git. Each verification
    # reads a fresh snapshot so a concurrent staging change remains observable.
    path = git(root, "rev-parse", "--path-format=absolute", "--git-path", "index",
               parent_index=True).removesuffix(b"\n")
    with tempfile.TemporaryDirectory(prefix="nexus-sdk-index-") as directory:
        index = Path(directory) / "index"
        shutil.copyfile(os.fsdecode(path), index)
        return git(root, "write-tree", index_file=index).decode().strip()


def dependency_snapshot(root, development_fixture=False):
    """Bind only explicit development dependencies to the real stage-0 index.

    A staged new or updated Gitlink is part of the nonpublishable worktree
    overlay. write-tree rejects conflicts and never stages or changes entries.
    Published sources continue to require the exact committed HEAD graph.
    """
    index = staged_tree(root) if development_fixture else None
    return tree_entries(root, index if index is not None else "HEAD"), index


def verify_preparation_snapshot(root, revision, index, *, selection=None, files=()):
    """Reject source or staged dependency changes across package preparation."""
    if git(root, "rev-parse", "HEAD").decode().strip() != revision:
        raise SDKError("Source commit changed while preparing the package")
    if index is not None and staged_tree(root) != index:
        raise SDKError("Source index changed while preparing the development fixture")
    if index is None and git(root, "status", "--porcelain",
                             "--untracked-files=normal", parent_index=True).strip():
        raise SDKError("Publishable source changed while preparing the package")
    for name, receipt in (*(selection.inputs if selection is not None else ()), *files):
        if stable_file(root, name)[1] != receipt:
            raise SDKError("Source input changed while preparing the package: " + name)


def dependency_entries(root, path):
    """Resolve one supplier directly for source review."""
    item = dependency(path)
    selection = resolve_selection(root)
    export = _exports(root, {path: item}, selection)[path]
    return _selected_entries(root, path, export)


def _selected_entries(root, path, export):
    """Select only the approved, tracked regular blobs for this mount."""
    entries = tree_entries(root / path)
    if not export.names.issubset(entries):
        raise SDKError("Committed supplier source graph is incomplete: " + path)
    chosen = {name: entries[name] for name in sorted(export.names)}
    if any(mode not in {"100644", "100755"} or kind != "blob"
           for mode, kind, _ in chosen.values()):
        raise SDKError("SDK supplier payload must contain regular tracked files: " + path)
    return chosen


def _selected(name, selection):
    parts = name.split("/")
    if ".git" in parts or "__pycache__" in parts:
        return False
    backend = selection.backend
    configuration_files = selection.configuration_files
    hosted = backend == "idf_freertos"
    if name.startswith(("soc/espressif/", "boards/espressif/", "integrations/esp_idf/",
                        "arch/esp_idf/", "os/esp_idf/", "platform/hosted/")):
        return hosted
    # Runtime.cmake loads the public Secure companion command at discovery.
    if name == "os/freertos/secure/Integration.cmake":
        return True
    if hosted:
        if name.startswith(("arch/arm/", "arch/native/", "boards/", "drivers/",
                            "platform/", "tools/configure/assemblies/",
                            "cmake/package/verification/")) or name == "cmake/package/verify_consumers.py":
            return False
        if name.startswith(("components/", "dependencies/", "os/")):
            return (name in HOSTED_PORT_FILES or name in configuration_files or
                    name.startswith(("os/include/", "os/private/")))
    if name.startswith("os/native/"):
        return selection.host_support
    if name.startswith(("os/freertos/", "os/threadx/")):
        return name.startswith(f"os/{backend}/") and not parts[-1].startswith("test_")
    if name == "os/reviewed_patch.py":
        return backend in {"freertos", "threadx"}
    if any(parent == "." or name == parent or name.startswith(parent + "/")
           for parent in selection.import_directories):
        return True
    if name in selection.verification_files:
        return True
    if name in HOST_SUPPORT_FILES or name.startswith("tests/"):
        return selection.host_support and name in HOST_SUPPORT_FILES
    if name.startswith(("boards/", "tools/configure/assemblies/")):
        return name in configuration_files
    if name.startswith("tools/configure/"):
        return (name in configuration_files or name in SDK_TOOL_FILES or
                name.endswith(".schema.json")
                or name == "tools/configure/README.md")
    if name.startswith(("tools/", "scripts/")):
        return name in SDK_TOOL_FILES or name in configuration_files
    if name.startswith("soc/"):
        path = selection.root / name
        return name == "soc/README.md" or source_packages.exports_any(
            selection.packages, path)
    if name.startswith("cmake/package/verification/external_provider/") or name.startswith(
            "cmake/package/verification/common_services/external/"):
        return False
    if name.startswith("cmake/package/verification/io_evolution/"):
        if "native-time-" in name and not selection.host_support:
            return False
        return name in IO_EVOLUTION_VERIFICATION_FILES
    if name.startswith(("dependencies/source/", "cmake/presets/")):
        return False
    return name in ROOT_FILES or parts[0] in ROOT_DIRS


def selected(name, *, root=SOURCE_ROOT, profile=None):
    """Apply the selected export ownership, independently of compiled units."""
    root = Path(root).absolute()
    selection = resolve_selection(root, profile)
    return _selected(name, selection)


def owned_source_files(root, entries, *, profile=None, selection=None):
    """Expand an exact source-tree view using declared production ownership."""
    root = Path(root).absolute()
    selection = resolve_selection(root, profile) if selection is None else selection
    if selection.root != root or (profile is not None and selection.profile != profile):
        raise SDKError("Source SDK selection does not match this root and profile")
    return tuple(sorted(name for name, (_, kind, _) in entries.items()
                        if kind == "blob" and _selected(name, selection)))


def check_source_exports(value, files, *, _prepare=safe_relative):
    """Require the frozen source member set before opening payload bytes.

    This is unsigned snapshot consistency. It does not authenticate a source
    when an actor can rewrite the checker and all of its declarations.
    """
    if not isinstance(value, dict) or set(value) != {"members", "packages"}:
        raise SDKError("Invalid source SDK export declaration")
    members, packages = value["members"], value["packages"]
    if (not isinstance(members, list) or not members or
            any(not isinstance(name, str) for name in members) or
            members != sorted(set(members)) or not isinstance(packages, list)):
        raise SDKError("Invalid source SDK export members")
    for name in members:
        _prepare(name)
    if any(name not in files for name in members):
        raise SDKError("Installed source SDK is missing required sources/licenses")
    ids, manifests = set(), set()
    for package in packages:
        if (not isinstance(package, dict) or set(package) != {"id", "manifest"}
                or not isinstance(package["id"], str) or
                re.fullmatch(r"[A-Za-z][A-Za-z0-9_-]{0,63}", package["id"]) is None):
            raise SDKError("Invalid source SDK package declaration")
        manifest = str(safe_relative(package["manifest"]))
        if (manifest not in members or not manifest.endswith("/package.json") or
                package["id"] in ids or manifest in manifests):
            raise SDKError("Missing or duplicate source SDK package manifest")
        ids.add(package["id"])
        manifests.add(manifest)
    return tuple(members)


def check_selected_source_scope(selection, members, files, *, _prepare=safe_relative):
    """Keep unselected SoC sources and undeclared platform files out of SDKs."""
    members = set(members)
    contracts = selection.verification_files
    for name in files:
        _prepare(name)
        if name.startswith("tests/integration/") and name not in contracts:
            raise SDKError("Unselected package contract in SDK: " + name)
        if name.startswith(("vendors/", "ext/")):
            if name in members:
                raise SDKError("Supplier cannot be a platform source member: " + name)
            continue
        if name not in members:
            raise SDKError("Unlisted platform source payload in SDK: " + name)
        if not _selected(name, selection):
            raise SDKError("Unselected source payload in SDK: " + name)


def source_export_declaration(root, members, *, selection=None):
    """Freeze the package identities and exact selected Git source members."""
    root = Path(root).absolute()
    selection = resolve_selection(root) if selection is None else selection
    return {"members": sorted(name for name in members
                              if not name.startswith(("vendors/", "ext/"))),
            "packages": [
        {"id": package.id,
         "manifest": package.manifest_path.relative_to(root).as_posix()}
        for package in selection.packages]}


def snapshot_files(source, entries, development_fixture=False, *, profile=None,
                   selection=None):
    """Select committed sources, or an explicit nonpublishable worktree view.

    Staged additions are tracked by the index but absent from HEAD and from
    Git's untracked list. Include both index and untracked paths only in the
    development overlay; publishable payloads retain committed-blob identity.
    """
    if selection is None:
        selection = resolve_selection(source, profile, entries=entries,
                                      development_fixture=development_fixture)
    names = set(owned_source_files(source, entries, selection=selection))
    if development_fixture:
        current = {name.decode(): ("100644", "blob", "")
                   for name in git(source, "ls-files", "--cached", "--others",
                                   "--exclude-standard", "-z",
                                   parent_index=True).split(b"\0") if name}
        names.update(owned_source_files(source, current, selection=selection))
    return names


def runtime_dependency_closure(profile=None, *, root=SOURCE_ROOT, selection=None):
    """Expand declared package suppliers and explicitly selected services."""
    root = Path(root).absolute()
    if selection is None:
        selection = resolve_selection(root, profile)
    else:
        if selection.root != root or (profile is not None and profile != selection.profile):
            raise SDKError("Source SDK selection does not match this root and profile")
        for name, receipt in selection.inputs:
            if stable_file(root, name)[1] != receipt:
                raise SDKError("Source SDK selection changed before use: " + name)
    records = {}

    def append(item):
        if item.scope != "runtime":
            raise SDKError("Invalid runtime supplier selection")
        if item.path in records:
            if records[item.path] != item:
                raise SDKError("Conflicting runtime supplier selection")
            return
        records[item.path] = item
        # F4 uses the built-in kernel port, not third-party port repositories.
        if item.identifier != "freertos":
            for child in children(item.path):
                append(child)

    for item in selection.direct_dependencies:
        append(item)
    return records


def dependency_declarations(root, item, entries=None):
    """Bind recursive transport to reviewed declarations and committed links."""
    descendants = children(item.path)
    module_file = root / item.path / ".gitmodules"
    if descendants or module_file.exists() or module_file.is_symlink():
        try:
            declared_modules(regular(root, item.path + "/.gitmodules").read_bytes(),
                             parent=item.path)
        except ValueError as error:
            raise SDKError("Invalid recursive dependency declaration: " +
                           item.path) from error
    if entries is not None:
        links = {name: row[2] for name, row in entries.items()
                 if row[1] == "commit"}
        try:
            verify_gitlinks(links, item.path)
        except ValueError as error:
            raise SDKError("Unregistered or changed recursive dependency Gitlink") from error


def dependency_records(root, entries, profile=None, *, selection=None):
    declared_modules(regular(root, ".gitmodules").read_bytes())
    try:
        verify_gitlinks({name: row[2] for name, row in entries.items()
                         if row[1] == "commit"}, None)
    except ValueError as error:
        raise SDKError("Unregistered or missing top-level dependency Gitlink") from error
    closure = runtime_dependency_closure(profile, root=root, selection=selection)
    records = []
    parent_entries = {None: entries}
    for path, item in closure.items():
        row = parent_entries[item.parent].get(relative_path(item))
        if not row or row[:2] != ("160000", "commit"):
            raise SDKError(f"Source commit has no required dependency Gitlink: {path}")
        checkout = root / safe_relative(path)
        if (checkout.resolve() != checkout or not (checkout / ".git").exists()
                or Path(git(checkout, "rev-parse", "--show-toplevel").decode()
                        .strip()).resolve() != checkout):
            raise SDKError(f"Initialize the pinned dependency before packaging: {path}")
        actual = git(checkout, "rev-parse", "HEAD").decode().strip()
        if actual != row[2]:
            raise SDKError(f"Initialize the pinned dependency before packaging: {path}")
        if git(checkout, "status", "--porcelain", "--untracked-files=all").strip():
            raise SDKError(f"Dependency checkout is dirty: {path}")
        origins = git(checkout, "config", "--local", "--get-all",
                      "remote.origin.url").decode().splitlines()
        if origins != [item.fetch_url]:
            raise SDKError(f"Dependency fetch origin is not approved: {path}")
        committed = tree_entries(checkout)
        dependency_declarations(root, item, committed)
        parent_entries[path] = committed
        if item.identifier == "freertos":
            freertos_transport.verify(root, selected_commit=actual,
                                      require_git=True, require_children=False)
        records.append({"path": path, "commit": actual,
                        "tree": git(checkout, "rev-parse", "HEAD^{tree}")
                        .decode().strip()})
    try:
        verify_alias_identities(records)
    except ValueError as error:
        raise SDKError("Dependency alias pin/tree differs from canonical mount") from error
    return records


def committed_blobs(root, entries):
    """Read Git blobs without checkout EOL/export transformations."""
    names = sorted(entries)
    request = "".join(entries[name][2] + "\n" for name in names).encode()
    result = subprocess.run(["git", "-c", "core.fsmonitor=false", "-C",
                             str(root), "cat-file", "--batch"],
                            input=request, capture_output=True,
                            env=git_environment())
    if result.returncode:
        raise SDKError("Cannot read the committed source objects")
    cursor = 0
    blobs = {}
    for name in names:
        end = result.stdout.find(b"\n", cursor)
        header = result.stdout[cursor:end].decode().split()
        if len(header) != 3 or header[0] != entries[name][2] or header[1] != "blob":
            raise SDKError("Source object identity is not a regular Git blob")
        size = int(header[2])
        cursor = end + 1
        data = result.stdout[cursor:cursor + size]
        cursor += size + 1
        if len(data) != size or hashlib.sha1(b"blob " + str(size).encode() + b"\0" + data).hexdigest() != entries[name][2]:
            raise SDKError("Committed source blob identity changed")
        blobs[name] = data
    if cursor != len(result.stdout):
        raise SDKError("Unexpected committed source object data")
    return blobs


def copy_file(source, output, name, data=None, executable=None):
    file = regular(source, name)
    if data is None:
        data = file.read_bytes()
    destination = output / safe_relative(name)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(data)
    destination.chmod(0o755 if (os.access(file, os.X_OK) if executable is None else executable) else 0o644)
    return digest(data)


def reviewed_import_directories(*, root=SOURCE_ROOT, profile=None, selection=None):
    """Use only frozen source-lock facts from the selected package set."""
    selection = resolve_selection(root, profile) if selection is None else selection
    return selection.import_directories


def validate_import_records(identity, *, root=SOURCE_ROOT, selection=None):
    """Require every reviewed import exactly once and bind its source tree."""
    records = identity["reviewed_imports"]
    expected = set(reviewed_import_directories(root=root, selection=selection))
    if (not isinstance(records, list) or len(records) != len(expected) or
            any(not isinstance(record, dict) or
                not isinstance(record.get("path"), str) or
                record.get("source_tree") != identity["source_tree"]
                for record in records) or
            {record["path"] for record in records} != expected):
        raise SDKError("Source SDK requires exact reviewed imports and owner tree")
    return records


def prepare(source, output, development_fixture=False, *, profile=None,
            backend="baremetal", components=(), host_support=False, packages=None):
    source = source.resolve()
    output = output.absolute()
    if output != output.resolve():
        raise SDKError("Source SDK output requires a canonical path without symlink or parent-directory aliases")
    if output.exists() or output.is_symlink():
        raise SDKError("Source SDK output must not already exist")
    if output.is_relative_to(source):
        raise SDKError("Prepare the relocatable source SDK outside its input checkout")
    if Path(git(source, "rev-parse", "--show-toplevel").decode().strip()).resolve() != source:
        raise SDKError("The source must be the actual Git repository root")
    revision = git(source, "rev-parse", "HEAD").decode().strip()
    source_tree = git(source, "rev-parse", "HEAD^{tree}").decode().strip()
    dirty = bool(git(source, "status", "--porcelain", "--untracked-files=normal",
                     parent_index=True).strip())
    if dirty and not development_fixture:
        raise SDKError("Publishable source SDK preparation rejects a dirty source checkout")
    entries = tree_entries(source, revision)
    selection = resolve_selection(source, profile, backend=backend,
        components=components, host_support=host_support, packages=packages,
        entries=entries, development_fixture=development_fixture)
    profile = selection.profile
    dependency_graph, index = dependency_snapshot(source, development_fixture)
    dependencies = dependency_records(source, dependency_graph, profile,
                                      selection=selection)
    suppliers.verify(source, dependencies)
    closure = {r["path"]: dependency(r["path"]) for r in dependencies}
    exports = _exports(source, closure, selection)
    imports = [reviewed_import(source / directory, source)
               for directory in reviewed_import_directories(
                   root=source, selection=selection)]
    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = Path(tempfile.mkdtemp(prefix=".nexus-source-sdk-", dir=output.parent))
    sdk = temporary / "share/nexus/src"
    sdk.mkdir(parents=True)
    files = {}
    source_receipts = []
    try:
        names = snapshot_files(source, entries, development_fixture,
                               profile=profile, selection=selection)
        source_blobs = {} if development_fixture else committed_blobs(source, {name: entries[name] for name in names})
        for name in sorted(names):
            entry = entries.get(name)
            if not (source / name).exists() and development_fixture:
                continue
            if entry and entry[0] not in ("100644", "100755"):
                raise SDKError("Source SDK requires regular Git blobs")
            data = source_blobs.get(name)
            if development_fixture:
                data, receipt = stable_file(source, name)
                source_receipts.append((name, receipt))
            files[name] = copy_file(source, sdk, name, data,
                                    entry[0] == "100755" if entry else None)
        # A development overlay can delete a committed path. Freeze the files
        # actually copied, rather than retaining that old tree member as live.
        source_members = tuple(sorted(files))
        for record in dependencies:
            dep = record["path"]
            dep_entries = _selected_entries(source, dep, exports[dep])
            blobs = committed_blobs(source / dep, {name: row for name, row in dep_entries.items() if row[1] == "blob"})
            for name, (mode, kind, blob) in dep_entries.items():
                if kind == "commit":
                    continue  # Copied from its own separately verified record.
                if mode not in ("100644", "100755"):
                    raise SDKError("Dependencies require regular tracked files")
                relative = dep + "/" + name
                files[relative] = copy_file(source, sdk, relative, blobs[name], mode == "100755")
        for name in _required_files(selection, exports):
            if name not in files:
                raise SDKError(f"Source SDK is incomplete: {name}")
        verify_preparation_snapshot(source, revision, index,
                                    selection=selection, files=source_receipts)
        manifest = {"schema": 3, "profile": profile, "kind": "nexus-installed-source-sdk",
                    "source_exports": source_export_declaration(source, source_members, selection=selection),
                    "source_revision": revision, "source_tree": source_tree,
                    "publishable": not development_fixture, "source_dirty": dirty,
                    "files_sha256": files, "dependencies": dependencies,
                    "reviewed_imports": imports,
                    "toolchains_lock_sha256": files["dependencies/toolchains.lock.json"],
                    "snapshot_sha256": digest(json.dumps(files, sort_keys=True, separators=(",", ":")).encode())}
        semantic_version = selection.semantic_version
        if semantic_version is None:
            raise SDKError("SDK preparation requires its source compatibility policy")
        config = (sdk / "cmake/package/NexusConfig.cmake.in").read_text().replace("@NEXUS_SDK_VERSION@", semantic_version)
        package = temporary / "lib/cmake/Nexus"
        package.mkdir(parents=True)
        (package / "NexusConfig.cmake").write_text(config)
        version = (sdk / "cmake/package/NexusConfigVersion.cmake.in").read_text().replace("@NEXUS_SDK_VERSION@", semantic_version)
        (package / "NexusConfigVersion.cmake").write_text(version)
        manifest["package_files_sha256"] = {
            "lib/cmake/Nexus/NexusConfig.cmake": digest((package / "NexusConfig.cmake").read_bytes()),
            "lib/cmake/Nexus/NexusConfigVersion.cmake": digest((package / "NexusConfigVersion.cmake").read_bytes())}
        (sdk / MANIFEST).write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
        verify(sdk)
        if dependency_records(source, dependency_graph, profile,
                              selection=selection) != dependencies:
            raise SDKError("Source dependencies changed while preparing the package")
        verify_preparation_snapshot(source, revision, index,
                                    selection=selection, files=source_receipts)
        temporary.rename(output)
    except BaseException:
        shutil.rmtree(temporary, ignore_errors=True)
        raise
    return manifest


def _inventory(root):
    """Observe both trees in a single walk, without following a linked child."""
    files = set()
    directories = {}
    pending = [(root, "")]
    while pending:
        directory, prefix = pending.pop()
        directories[directory] = filesystem_identity(directory)
        with os.scandir(directory) as entries:
            for entry in entries:
                name = prefix + entry.name
                if entry.is_dir(follow_symlinks=False):
                    pending.append((Path(entry.path), name + "/"))
                else:
                    files.add(name)
    return files, directories


def verify(root):
    root = root.absolute()
    if root.is_symlink() or not root.is_dir() or root.resolve() != root:
        raise SDKError("Installed source SDK root must be a regular directory")
    if root.parts[-3:] != ("share", "nexus", "src"):
        raise SDKError("Relocate the complete installed SDK prefix, not its source subtree")
    prefix = root.parents[2]
    # Capture the CMake side before reading the first source. It may have
    # changed even if a replacement export has exactly the original contents.
    package_dirs = (prefix, prefix / "share", prefix / "share/nexus",
                    prefix / "lib", prefix / "lib/cmake", prefix / "lib/cmake/Nexus")
    package_identity = {path: filesystem_identity(path)
                        for path in package_dirs if path.is_dir()}
    actual, directory_identity = _inventory(root)
    manifest = _Member.prepare(root, MANIFEST)
    raw_identity, first_identity = manifest.read()
    checked = [(manifest, first_identity)]
    identity = json.loads(raw_identity, object_pairs_hook=object_pairs)
    fields = {"schema", "profile", "kind", "source_revision", "source_tree", "publishable", "source_dirty",
              "files_sha256", "dependencies", "reviewed_imports", "toolchains_lock_sha256", "snapshot_sha256",
              "package_files_sha256", "source_exports"}
    if (set(identity) != fields or type(identity["schema"]) is not int or
            identity["schema"] != 3 or identity["kind"] != "nexus-installed-source-sdk"):
        raise SDKError("Unsupported installed source SDK identity")
    if any(not isinstance(identity[key], str) or not HEX40.fullmatch(identity[key]) for key in ("source_revision", "source_tree")):
        raise SDKError("Invalid source Git identity")
    if any(type(identity[key]) is not bool for key in ("publishable", "source_dirty")):
        raise SDKError("Invalid source SDK provenance flags")
    if identity["publishable"] and identity["source_dirty"]:
        raise SDKError("A dirty source SDK cannot be publishable")
    files = identity["files_sha256"]
    if not isinstance(files, dict) or not files:
        raise SDKError("Source SDK requires a complete file identity")
    # Share only lexical paths between the declaration, ownership and payload
    # passes. Each read still checks current filesystem identities and bytes.
    directories = {}

    @cache
    def prepare_member(name):
        return _Member.prepare(root, name, directories)

    check_source_exports(identity["source_exports"], files, _prepare=prepare_member)
    # Missing mandatory names already disqualify the manifest. Reject before
    # reading payload bytes; accepted manifests still undergo every check below.
    raw_profile = identity["profile"]
    if not isinstance(raw_profile, dict) or set(raw_profile) != {
            "backend", "components", "host_support", "packages"} or type(
                raw_profile["host_support"]) is not bool:
        raise SDKError("Source SDK requires its exact dependency selection")
    early_required = (*ROOT_FILES, *SDK_TOOL_FILES, *CONFIGURATION_FILES,
        *(HOST_SUPPORT_FILES if raw_profile["host_support"] else ()))
    if any(name not in files for name in early_required):
        raise SDKError("Installed source SDK is missing required sources/licenses")
    selection = resolve_selection(root, raw_profile,
        package_records=identity["source_exports"]["packages"])
    profile = selection.profile
    check_selected_source_scope(selection, identity["source_exports"]["members"], files,
                                _prepare=prepare_member)
    closure = runtime_dependency_closure(profile, root=root, selection=selection)
    lock_receipts = {}
    exports = _exports(root, closure, selection, receipts=lock_receipts)
    for name in _required_files(selection, exports):
        if name not in files:
            raise SDKError("Installed source SDK is missing required sources/licenses: " + name)
    for name, expected in selection.device_inputs.items():
        if files.get(name) != expected:
            raise SDKError("Catalogued vendor device file differs from its lock: " + name)
    for name, expected in files.items():
        if not isinstance(expected, str) or not HEX64.fullmatch(expected):
            raise SDKError("Invalid source SDK file digest")
        member = prepare_member(name)
        _, actual_file = member.read()
        if name in lock_receipts and actual_file != lock_receipts[name]:
            raise SDKError("Source SDK supplier lock changed during verification: " + name)
        checked.append((member, actual_file))
        if actual_file[0] != expected:
            raise SDKError(f"Source SDK file identity changed: {name}")
    if actual != set(files) | {MANIFEST}:
        raise SDKError("Installed source SDK has missing or additional files")
    declarations = source_export_declaration(root, identity["source_exports"]["members"],
                                              selection=selection)
    if declarations != identity["source_exports"]:
        raise SDKError("Source SDK package declarations differ from source exports")
    if identity["snapshot_sha256"] != digest(json.dumps(files, sort_keys=True, separators=(",", ":")).encode()):
        raise SDKError("Source snapshot file-map identity changed")
    if identity["toolchains_lock_sha256"] != files["dependencies/toolchains.lock.json"]:
        raise SDKError("Toolchain lock identity differs from packaged source")
    package_files = identity["package_files_sha256"]
    expected_exports = {"lib/cmake/Nexus/NexusConfig.cmake", "lib/cmake/Nexus/NexusConfigVersion.cmake"}
    if not isinstance(package_files, dict) or set(package_files) != expected_exports:
        raise SDKError("Source SDK requires its exported CMake package identity")
    for name, expected in package_files.items():
        if not isinstance(expected, str) or not HEX64.fullmatch(expected):
            raise SDKError("Exported CMake package identity changed")
        member = _Member.prepare(prefix, name)
        _, exported = member.read()
        checked.append((member, exported))
        if exported[0] != expected:
            raise SDKError("Exported CMake package identity changed")
    records = identity["dependencies"]
    if not isinstance(records, list) or (not records and profile["backend"] != "idf_freertos"):
        raise SDKError("Source SDK requires dependency commit identities")
    paths = set()
    for record in records:
        if not isinstance(record, dict) or set(record) != {"path", "commit", "tree"}:
            raise SDKError("Invalid source SDK dependency record")
        path = str(safe_relative(record["path"]))
        if path in paths or any(not isinstance(record[key], str) or not HEX40.fullmatch(record[key]) for key in ("commit", "tree")):
            raise SDKError("Invalid or duplicate source SDK dependency identity")
        if (path in selection.catalog_core_commits and
                record["commit"] != selection.catalog_core_commits[path]):
            raise SDKError("Device catalog Core commit differs from its installed dependency")
        if not any(name.startswith(path + "/") for name in files):
            raise SDKError("Dependency provenance has no packaged source")
        paths.add(path)
    if paths != set(closure):
        raise SDKError("Source SDK dependency set differs from the reviewed catalogue")
    expected = suppliers.check_exports(exports, files, records)
    imports = reviewed_import_directories(root=root, selection=selection)
    for name in files:
        if (name.startswith(("vendors/", "ext/")) and name not in expected
                and not any(name.startswith(path + "/") for path in imports)):
            raise SDKError("Unselected supplier payload in source SDK: " + name)
    try:
        verify_alias_identities(records)
    except ValueError as error:
        raise SDKError("Dependency alias pin/tree differs from canonical mount") from error
    declared_modules(regular(root, ".gitmodules").read_bytes())
    for item in closure.values():
        dependency_declarations(root, item)
    suppliers.verify(root, records, source_sdk=True)
    for record in validate_import_records(identity, root=root, selection=selection):
        imported = root / record["path"]
        notices = {item["path"]: regular(imported, item["path"]).read_bytes()
                   for item in record.get("notices", [])}
        lock_contents = regular(imported, "source.lock.json").read_bytes()
        validate_import_record(record, lock_contents, notices,
                               identity["source_revision"])
        # A rehashed package map cannot replace the reviewed upstream closure.
        # Reuse the same byte verifier used during preparation, then close its
        # auxiliary file set against the recorded origin and license notices.
        verify_vendor_import(imported)
        expected = {"source.lock.json", *notices,
                    *(item["path"] for item in parse_json(lock_contents)["files"])}
        actual_import = {path.relative_to(imported).as_posix()
                         for path in imported.rglob("*")
                         if path.is_file() or path.is_symlink()}
        if actual_import != expected:
            raise SDKError("Source SDK contains files outside the reviewed import")
    for name, receipt in selection.inputs:
        if stable_file(root, name)[1] != receipt:
            raise SDKError("Source SDK package metadata changed during verification")
    # An external verifier can take time. Reject late rewrites, same-content
    # replacements, chmod and file-set changes rather than returning an old
    # proof for the current SDK. Every hash and filesystem identity is retained.
    for member, first in checked:
        try:
            _, final = member.read()
        except (SDKError, OSError) as error:
            raise SDKError("Source SDK changed during verification: " + member.name) from error
        if final != first:
            raise SDKError("Source SDK changed during verification: " + member.name)
    final_files, final_directories = _inventory(root)
    if final_files != actual:
        raise SDKError("Source SDK file set changed during verification")
    # Close the final content sweep as well: a file checked early in that sweep
    # may have changed while a later file was being read. This is an observed
    # stability window; callers still need an immutable SDK during actual use.
    for member, (_, first_filesystem) in checked:
        if member.identity() != first_filesystem:
            raise SDKError("Source SDK input changed during closing proof: " + member.name)
    # An early directory can be replaced while later siblings are scanned.
    if (final_directories != directory_identity or len(package_identity) != len(package_dirs)
            or any(filesystem_identity(path) != first
                   for path, first in (directory_identity | package_identity).items())):
        raise SDKError("Source SDK directories changed during verification")
    return identity


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--development-fixture", action="store_true")
    parser.add_argument("--verify", type=Path)
    parser.add_argument("--backend", choices=("baremetal", "freertos", "threadx", "idf_freertos"),
                        default="baremetal")
    parser.add_argument("--component", action="append", default=[])
    parser.add_argument("--host-support", action="store_true")
    parser.add_argument("--package", action="append", default=None,
                        help="Explicit package ID; repeat to select several")
    args = parser.parse_args(argv)
    try:
        if args.verify:
            if (args.source or args.output or args.development_fixture or args.component or
                    args.host_support or args.package or args.backend != "baremetal"):
                raise SDKError("Verification cannot also prepare a source package")
            result = verify(args.verify)
        elif args.source and args.output:
            result = prepare(args.source, args.output, args.development_fixture,
                             backend=args.backend, components=args.component,
                             host_support=args.host_support, packages=args.package)
        else:
            raise SDKError("Use --source/--output to prepare, or --verify to inspect")
    except (SDKError, OSError, ValueError, TypeError, KeyError) as exc:
        print(f"Source SDK rejected: {exc}", file=sys.stderr)
        return 1
    print(json.dumps({"kind": "nexus_source_sdk_summary", "sdk_kind": result["kind"],
                      "backend": result["profile"]["backend"],
                      "source_revision": result["source_revision"],
                      "publishable": result["publishable"], "files": len(result["files_sha256"]),
                      "snapshot_sha256": result["snapshot_sha256"]}, sort_keys=True))
    return 0


def _required_source_members(root, *, selection=None):
    """Project checkout ownership or the installed snapshot's frozen members."""
    if (root / MANIFEST).is_file():
        identity = json.loads((root / MANIFEST).read_bytes(), object_pairs_hook=object_pairs)
        if identity.get("schema") != 3:
            raise SDKError("Unsupported installed source SDK identity")
        return check_source_exports(identity.get("source_exports"),
                                    identity.get("files_sha256", {}))
    selection = resolve_selection(root) if selection is None else selection
    entries = {}
    for name in ROOT_FILES:
        if (root / name).is_file():
            entries[name] = ("100644", "blob", "")
    directories = [root / directory for directory in ROOT_DIRS if directory != "soc"]
    if selection.backend == "idf_freertos":
        directories.append(root / "soc/espressif")
    directories.extend(scope for package in selection.packages
                       for scope in package.export_roots)
    for directory in directories:
        for path in directory.rglob("*"):
            if path.is_file() and not path.is_symlink():
                entries[path.relative_to(root).as_posix()] = ("100644", "blob", "")
    if (root / "soc/README.md").is_file():
        entries["soc/README.md"] = ("100644", "blob", "")
    # Verification sources intentionally live outside production roots.
    for name in (*SDK_VERIFICATION_FILES, *selection.verification_files):
        if (root / name).is_file():
            entries[name] = ("100644", "blob", "")
    return owned_source_files(root, entries, selection=selection)


CONFIGURATION_FILES = frozenset(name for mode in ("platform", "runtime")
    for name in configuration_dependencies.source_names(mode, None, sdk=True))


@cache
def default_source_files():
    """Inventory for checkout contract tests. Actual SDKs resolve their own profile."""
    return frozenset(_required_source_members(SOURCE_ROOT)).union(
        CONFIGURATION_FILES, SDK_TOOL_FILES)


if __name__ == "__main__":
    raise SystemExit(main())
