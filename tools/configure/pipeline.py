"""Typed joins for the platform configuration passes.

The device graph consumes execution and memory decisions together. The
target pass admits their combined use against the exact selected hardware.
No stage reopens the assembly or reconstructs selections from a projection.
"""
from collections.abc import Mapping
from dataclasses import dataclass
from pathlib import Path

from tools.configure import fact_references, usb_pma
from tools.configure.authored import AuthoredAssembly
from tools.configure.device_graph import DeviceGraphResolution
from tools.configure.ir import ClockPlanIR, ExternalMemoryRegionIR, FactoryOptions
from tools.configure.providers.common import fail


@dataclass(frozen=True)
class IntentPlan:
    """Authored choices and the two catalogue inputs consumed by admission."""
    path: Path
    assembly: AuthoredAssembly
    factory: FactoryOptions
    platform_metadata: Mapping
    component_entries: Mapping
    inputs: tuple[Path, ...]


@dataclass(frozen=True)
class TargetPlan:
    """Hardware-dependent decisions available only after graph validation."""
    clock_plan: ClockPlanIR | None
    external_memory: tuple[ExternalMemoryRegionIR, ...]


def admit_target(root, intent: IntentPlan, facts, execution, memory,
                 graph: DeviceGraphResolution) -> TargetPlan:
    """Validate interacting hardware, kernel, clock and storage decisions."""
    assembly, assembly_path = intent.assembly, intent.path
    board, provider = facts.board, facts.provider
    variant, references = facts.variant, facts.references
    backend = assembly.backend
    clock, clock_plan = execution.clock, execution.clock_plan
    validate_kernel = getattr(provider, "validate_kernel_assembly", None)
    if validate_kernel is not None:
        validate_kernel(assembly, board, execution.cpu, execution.kernel, clock["core_hz"],
                        graph.controllers, root, assembly_path)
    hardware_scope = getattr(provider, "validate_hardware_assembly", None)
    if hardware_scope is not None:
        hardware_scope(assembly, board, graph.controllers, root, assembly_path)
    selection_policy = getattr(provider, "SELECTION", None)
    if selection_policy is not None:
        selection_policy.validate_assembly_context(
            backend=backend, clock_profile=assembly.clock_profile,
            power=assembly.power, controllers=graph.controllers)
    if references is not None:
        review = fact_references.select_review(references, variant["device"])
        profile = fact_references.admit_selection(
            review, graph.controllers, backend, profiles=provider.REFERENCE_PROFILES)
        documents = references["documents"]
        if profile is None:
            names = (review["manual"],)
            review_label = review["status"]
        else:
            names = (review["manual"], review["document"])
            review_label = review["software_audit"]["profile"]
        provenance = "; ".join(
            documents[name]["document_id"] + " Rev" + documents[name]["revision"]
            for name in names)
        clock_plan = {**clock_plan,
            "reviewed_revision_ids": profile.reviewed_revision_ids if profile else (),
            "provenance": provenance + "; selected software review " + review_label}
    consumer_clocks = getattr(provider, "validate_clock_consumers", None)
    if consumer_clocks is not None:
        consumer_clocks(clock_plan, graph.controllers)
    external_memory_policy = getattr(provider, "EXTERNAL_MEMORY", None)
    external_memory = (external_memory_policy.resolve(
        memory.budget, graph.devices,
        assembly=assembly, variant=variant)
        if external_memory_policy is not None else ())
    return TargetPlan(ClockPlanIR.from_validated(clock_plan) if clock_plan is not None else None,
                      tuple(external_memory))


def st_usb_allowed(context) -> bool:
    """Use the selected package vendor, with the built-in Native test model only."""
    if context.package is not None:
        return context.package.vendor == "stm32"
    return (not context.external and context.descriptor.family == "native"
            and context.provider.MODEL)


def admit_components(components, facts, graph: DeviceGraphResolution) -> tuple[str, ...]:
    """Check target licensing and mode requirements against selected owners."""
    if ({"st-usb-device", "st-usb-host"}.intersection(components) and
            not st_usb_allowed(facts.provider_context)):
        fail("ST USB middleware requires an ST target (SLA0044 section 4)")
    if ("st-usb-device" not in components and any(
            item.mode == usb_pma.NOTIFY for item in graph.controllers)):
        fail("USB PMA notification requires the ST USB Device component")
    return tuple(components)
