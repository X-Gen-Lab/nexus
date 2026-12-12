"""Project reviewed source locks into one per-call SDK export closure."""
from dataclasses import dataclass
import hashlib
from importlib import import_module
import re

from tools.configure.metadata import parse_json
from tools.maintenance import (
    cmsis_device_lock, component_lock, coremqtt_lock, freertos_transport,
    lwip_lock, mbedtls_lock, mcuboot_lock, st_usb_lock, threadx_lock,
)
from tools.maintenance.source_catalogue import dependency


# These locks share a verifier protocol. Paths, licenses and file lists belong
# to the selected supplier declarations, not to the SDK transport.
_PROTOCOLS = {"lwip": lwip_lock, "coremqtt": coremqtt_lock, "mcuboot": mcuboot_lock}
_USB = {"stm32_usb_device": "device", "stm32_usb_host": "host"}


@dataclass(frozen=True)
class Export:
    """Immutable names for one selection, never proof of the current filesystem."""

    names: frozenset[str]
    digests: tuple[tuple[str, str], ...] = ()
    pin: tuple[str, str] | None = None


def _driver(item):
    try:
        return import_module("tools.maintenance." + item.paired_driver_checker)
    except ImportError as error:
        raise ValueError("Missing required paired driver checker for " + item.path) from error


def _reviewed_export(item, data):
    """Bind each path and byte to one reviewed Git source, including its notice."""
    if hashlib.sha256(data).hexdigest() != item.sdk_export_sha256:
        raise ValueError("Source SDK supplier lock differs from the reviewed export: " + item.path)
    lock = parse_json(data)
    if (lock["schema_version"] != 1 or lock["kind"] != "nexus-reviewed-sdk-export"
            or lock["identifier"] != item.identifier or lock["path"] != item.path
            or lock["repository"] != item.upstream_url or lock["fetch_url"] != item.fetch_url
            or lock["license"]["path"] != item.notice or not lock["license"]["expression"]
            or item.notice not in lock["files"]
            or not all(re.fullmatch("[0-9a-f]{40}", lock[k]) for k in ("commit", "tree"))
            or not all(re.fullmatch("[0-9a-f]{64}", value) for value in lock["files"].values())):
        raise ValueError("Invalid reviewed SDK supplier declaration: " + item.path)
    return Export(frozenset(lock["files"]), tuple(lock["files"].items()),
                  (lock["commit"], lock["tree"]))


def _export(item, lock, device_inputs):
    if item.paired_driver_checker is not None:
        names = _driver(item).contract(lock)
    elif item.component_source:
        names = component_lock.contract(lock, item.identifier)["files"]
    elif item.identifier in _PROTOCOLS:
        names = _PROTOCOLS[item.identifier].contract(lock)["files"]
    elif item.identifier in _USB:
        names = lock["files"]
    elif item.identifier == "threadx":
        names = threadx_lock.contract(lock)
    elif item.source_lock == mbedtls_lock.LOCK_NAME:
        names = mbedtls_lock.record(lock, item.path)["files"]
    elif lock is not None:
        names = cmsis_device_lock.contract(lock)
        owner = cmsis_device_lock.REVIEWED_DEVICES[lock["selected_part"]]
        if owner["directory"] != item.path or owner["lock_name"] != item.source_lock:
            raise ValueError("Device lock belongs to another SDK supplier")
        # The catalog covers device-specific pairs. The source lock also
        # owns common headers and the notice outside those pairs.
        return Export(frozenset(names), tuple((name, record["sha256"])
                      for name, record in lock["files"].items()))
    else:
        # The selected package may own its complete device directory.
        # Never fall back to copying an entire unreviewed mount.
        names = {name.removeprefix(item.path + "/") for name in device_inputs
                 if name.startswith(item.path + "/")}
        if not names:
            raise ValueError("No selected SDK supplier export for " + item.path)
    return Export(frozenset(names) | {item.notice})


def project(items, device_inputs, read):
    """Parse each selected lock once. The nested TLS mounts share one lock."""
    locks = {}
    result = {}
    for item in items:
        name = item.source_lock
        if item.sdk_export_sha256 is not None:
            result[item.path] = _reviewed_export(item, read(name))
            continue
        if name is not None and name not in locks:
            lock = parse_json(read(name))
            locks[name] = (mbedtls_lock.contract(lock)
                           if name == mbedtls_lock.LOCK_NAME else lock)
        result[item.path] = _export(item, locks.get(name), device_inputs)
    return result


def check_exports(exports, files, records):
    """Reject even a self-consistent outer manifest with a changed supplier."""
    pins = {r["path"]: (r["commit"], r["tree"]) for r in records}
    expected = set()
    for path, export in exports.items():
        if export.pin is not None and pins[path] != export.pin:
            raise ValueError("Source SDK supplier Git identity changed: " + path)
        for name, digest in export.digests:
            if files.get(path + "/" + name) != digest:
                raise ValueError("Source SDK supplier bytes differ from reviewed lock: "
                                 + path + "/" + name)
        expected.update(path + "/" + name for name in export.names)
    return expected


def verify(root, records, *, source_sdk=False):
    """Run original byte, transport, pairing and Git checks for selected mounts."""
    records = {record["path"]: record for record in records}
    for path, record in records.items():
        item = dependency(path)
        identity = None
        if item.component_source:
            identity = component_lock.verify(root, item.identifier, source_sdk=source_sdk)
        elif item.identifier == "freertos":
            freertos_transport.verify(root, selected_commit=record["commit"],
                                      require_git=not source_sdk, require_children=False)
        elif item.identifier == "threadx":
            if (record["commit"], record["tree"]) != threadx_lock.SDK_REVISION:
                raise ValueError("ThreadX commit/tree differs from reviewed source")
            arguments = {"packaged_commit": record["commit"]} if source_sdk else {}
            threadx_lock.verify(root / path, root / item.source_lock, "linux", **arguments)
        elif item.identifier in _PROTOCOLS:
            verifier = _PROTOCOLS[item.identifier]
            if source_sdk and (record["commit"] != verifier.COMMIT or record["tree"] != verifier.TREE):
                raise ValueError("Source SDK supplier identity differs from reviewed source: " + path)
            verifier.verify(root / path, root / item.source_lock,
                            **({"source_sdk": True} if source_sdk else {}))
        elif item.identifier == "mbedtls":
            arguments = ({"source_sdk": True, "dependency_records": list(records.values())}
                         if source_sdk else {})
            mbedtls_lock.verify(root / path, root / item.source_lock, **arguments)
        elif item.identifier in _USB:
            identity = st_usb_lock.verify(root, _USB[item.identifier], source_sdk=source_sdk)
        elif item.paired_driver_checker is not None:
            official = _driver(item)
            for directory, tree in ((official.DIRECTORY, official.TREE),
                                    (official.CMSIS_DIRECTORY, official.CMSIS_TREE)):
                if records[directory]["tree"] != tree:
                    raise ValueError("Paired supplier tree differs from reviewed source: "
                                     + directory)
            arguments = ({"packaged_commit": records[official.DIRECTORY]["commit"],
                          "packaged_cmsis_commit": records[official.CMSIS_DIRECTORY]["commit"]}
                         if source_sdk else {})
            official.verify(root / official.DIRECTORY, root / official.LOCK_NAME,
                            root / official.CMSIS_DIRECTORY, **arguments)
        if identity is not None and (record["commit"], record["tree"]) != (
                identity["commit"], identity["tree"]):
            raise ValueError("SDK supplier identity differs from reviewed source: " + path)
