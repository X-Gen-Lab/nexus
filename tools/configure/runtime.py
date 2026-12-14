#!/usr/bin/env python3
"""Resolve one external CPU runtime assembly without inventing a SoC or board."""
from __future__ import annotations

import argparse
from collections.abc import Mapping
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import sys
import tomllib
from types import MappingProxyType

# Direct CLI execution binds only this checkout or relocated SDK.
if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.configure import cpu, kernel, metadata, bundle, dependencies, sdk
from tools.configure.records import freeze, thaw
from tools.configure.validation import obj


ROOT = Path(__file__).resolve().parents[2]


class RuntimeError(ValueError):
    """The assembly or output ownership contract was rejected."""


@dataclass(frozen=True)
class RuntimeIR:
    profile: cpu.CpuProfileIR
    platform_metadata: Mapping
    kernel: kernel.ResolvedKernel
    optimization: str
    clock_hz: int
    input_sha256: str
    inputs: Mapping[str, str]
    snapshots: Mapping[str, bytes]

    @property
    def backend(self):
        return self.profile.backend

    def __post_init__(self):
        if getattr(self.kernel, "lowpower_port", None) == "timebase":
            raise RuntimeError("CPU-only lowpower runtime requires reviewed SoC timer facts")

    def projection(self):
        """One CPU contract for identity checks and all emitted products."""
        return {"schema_version": 1, "platform_metadata": thaw(self.platform_metadata),
                "cpu_profile": self.profile.to_dict(),
                "kernel_profile": thaw(self.kernel),
                "clock_hz": self.clock_hz, "optimization": self.optimization,
                "input_sha256": self.input_sha256}

    @property
    def configuration_sha256(self):
        return _digest(self.projection())


def _digest(record):
    return hashlib.sha256(json.dumps(
        record, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def _path(path):
    result = Path(os.path.abspath(path))
    if any(part.is_symlink() for part in (result, *result.parents)):
        raise RuntimeError(f"Runtime path must not contain a symlink: {result}")
    return result


def resolve(assembly):
    """Return immutable validated input identities and CPU contracts."""
    try:
        assembly = _path(assembly)
        snapshots = {}
        installed = sdk.verify(ROOT, snapshots=snapshots)
        policy_path = _path(ROOT / metadata.POLICY)
        policy_bytes, _ = metadata.snapshot(policy_path)
        platform_metadata = metadata.policy_contract(
            metadata.parse_json(policy_bytes),
            expected_factory_epoch=metadata.FACTORY_ABI_EPOCH)
        authored = assembly.read_bytes()
        choices = tomllib.loads(authored.decode("utf-8"))
        obj(choices, {"schema_version", "cpu_facts", "backend", "optimization"},
            {"os"}, "Runtime assembly")
        if type(choices["schema_version"]) is not int or choices["schema_version"] != 1:
            raise RuntimeError("Unsupported runtime assembly schema")
        relative = choices["cpu_facts"]
        if not isinstance(relative, str) or not relative or Path(relative).is_absolute():
            raise RuntimeError("cpu_facts must be a nonempty assembly-relative path")
        facts_path = _path(assembly.parent / relative)
        content = facts_path.read_bytes()
        facts = metadata.parse_json(content)
        obj(facts, {"schema_version", "cpu", "irq", "clock_hz"}, context="CPU package")
        if type(facts["schema_version"]) is not int or facts["schema_version"] != 1:
            raise RuntimeError("Unsupported CPU facts schema")
        hz = facts["clock_hz"]
        if type(hz) is not int or not 1 <= hz <= 0xFFFFFFFF:
            raise RuntimeError("CPU clock_hz must be a positive uint32 fact")
        if choices["backend"] not in {"baremetal", "freertos", "threadx"}:
            raise RuntimeError("Unsupported runtime backend")
        if installed is not None:
            packaged = installed["profile"]["backend"]
            if packaged == "idf_freertos" or choices["backend"] not in ("baremetal", packaged):
                raise RuntimeError(
                    f"Source SDK {packaged} cannot supply CPU runtime {choices['backend']}")
        if choices["optimization"] not in {"O0", "Og", "O2", "Os", "O3"}:
            raise RuntimeError("Unsupported runtime optimization")
        profile = cpu.resolve(facts["cpu"], facts["irq"], choices["backend"])
        policy = kernel.resolve(choices.get("os"), profile, hz)
        profile = kernel.bind(profile, policy)
        digest = hashlib.sha256()
        inputs = {"assembly": assembly, "cpu_facts": facts_path,
                  "platform_metadata": policy_path}
        snapshots.update({assembly: authored, facts_path: content, policy_path: policy_bytes})
        if ROOT / sdk.MANIFEST in snapshots:
            inputs["sdk_manifest"] = ROOT / sdk.MANIFEST
        for name, path in inputs.items():
            label = name.replace("_", "-").encode()
            data = snapshots[path]
            digest.update(label + b"\0" + len(data).to_bytes(8, "big") + data)
        return RuntimeIR(
            profile, freeze(platform_metadata), policy, choices["optimization"], hz,
            digest.hexdigest(), MappingProxyType({name: str(path) for name, path in inputs.items()}),
            MappingProxyType({str(path): data for path, data in snapshots.items()}))
    except (OSError, ValueError, TypeError, KeyError) as error:
        if isinstance(error, RuntimeError):
            raise
        raise RuntimeError(str(error)) from error


def _emit(result: RuntimeIR, output):
    """Project the frozen selection. No backend policy is resolved here."""
    record = result.projection()
    digest = _digest(record)
    record["configuration_sha256"] = digest
    (output / "resolved-cpu.json").write_text(
        json.dumps(record, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    cmake = [*cpu.selection_lines(result.profile), *kernel.selection_lines(result.kernel),
             f'set(NEXUS_OPTIMIZATION "{result.optimization}")',
             f'set(NEXUS_CONFIG_SHA256 "{digest}")',
             'set(NEXUS_SOC_FAMILY "cpu-runtime")']
    (output / "selection.cmake").write_text("\n".join(cmake) + "\n", encoding="utf-8")
    header = ["/* Generated from one validated CPU runtime assembly. */",
              "#ifndef NEXUS_CONFIG_H", "#define NEXUS_CONFIG_H",
              f'#define NEXUS_CONFIG_SHA256 "{digest}"',
              f"#define NEXUS_CORE_HZ {result.clock_hz}u",
              f"#define NEXUS_BACKEND_{result.backend.upper()} 1",
              *cpu.header_lines(result.profile), *kernel.header_lines(result.kernel),
              *metadata.header_lines(record["platform_metadata"]),
              "#endif", ""]
    (output / "nexus_config.h").write_text("\n".join(header), encoding="utf-8")


def configure(assembly, output):
    """Withdraw old output before resolution; preserve unchanged output times."""
    try:
        assembly, output = _path(assembly), _path(output)
        if output == assembly or output in assembly.parents:
            raise RuntimeError("Runtime output must not replace an input or source parent")
        # Check input containment before deleting any old owned bundle. A
        # marker proves output ownership, never permission to erase inputs.
        try:
            authored = tomllib.loads(assembly.read_text(encoding="utf-8"))
            relative = authored.get("cpu_facts")
        except (OSError, ValueError):
            relative = None
        if isinstance(relative, str):
            source = Path(os.path.abspath(assembly.parent / relative)).resolve()
            if output == source or output in source.parents:
                raise RuntimeError("Runtime output must not replace input facts or their parent")
        policy_source = _path(ROOT / metadata.POLICY)
        if output == policy_source or output in policy_source.parents:
            raise RuntimeError("Runtime output must not replace platform metadata")
        inputs = [assembly, ROOT, policy_source]
        if isinstance(relative, str):
            inputs.append(source)
        def fail(message):
            raise RuntimeError(message)
        with bundle.transaction(output, ".nexus-runtime-bundle",
                                inputs=inputs, fail=fail) as temporary:
            initial_code_paths, initial_code_identity = dependencies.snapshot(
                mode="runtime", sdk=sdk.installed(ROOT))
            result = resolve(assembly)
            dependencies.verify(initial_code_paths, initial_code_identity)
            code_paths, code_identity = dependencies.selected(
                initial_code_paths, initial_code_identity, backend=result.backend)
            _emit(result, temporary)
            (temporary / "input_paths.json").write_text(
                json.dumps(dict(result.inputs), indent=2, sort_keys=True) + "\n",
                encoding="utf-8")
            (temporary / ".nexus-runtime-bundle").write_text(
                "Nexus authored CPU runtime bundle\n", encoding="utf-8")
            dependencies.emit(temporary, code_paths, code_identity)
            for source, snapshot in result.snapshots.items():
                if _path(source).read_bytes() != snapshot:
                    raise RuntimeError("Runtime inputs changed during generation")
            dependencies.verify(initial_code_paths, initial_code_identity)
        return result
    except (OSError, ValueError, TypeError, KeyError) as error:
        if isinstance(error, RuntimeError):
            raise
        raise RuntimeError(str(error)) from error


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--assembly", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        configure(args.assembly, args.output)
        return 0
    except RuntimeError as error:
        print(f"Runtime configuration rejected: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
