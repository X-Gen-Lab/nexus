"""Selected ADC sequence policy and graph-local reviewed group decisions."""

import re

from tools.configure.pinmux import FixedRoutePinMuxPolicy
from tools.configure.providers.common import fail, integer, mode_traits, sequence

RESOLUTION_BITS = (6, 8, 10, 12)


def _pin_channels(route, provider):
    """Read channel authority from the selected pin-routing contract."""
    if isinstance(getattr(provider, "PINMUX_POLICY", None), FixedRoutePinMuxPolicy):
        channels = {}
        for pin in route["pins"]:
            role = re.fullmatch(r"in([0-9]|1[0-5])", pin["function"])
            if role is None:
                fail("Fixed ADC route requires an explicit analog channel role")
            channels[pin["pin"]] = int(role[1])
        return channels
    mapping = getattr(provider, "ADC_PIN_CHANNELS", None)
    if mapping is None:
        return None
    channels = {}
    for pin in route["pins"]:
        key = (route["controller"], pin["pin"])
        if key not in mapping:
            fail("ADC controller/pin lacks a reviewed channel mapping")
        channels[pin["pin"]] = mapping[key]
    return channels


def validate_selection(selection, route, provider):
    """Admit only the selected reviewed analog pins, sample and IRQ mode."""
    if not {"channels", "sample_times", "reference_mv"}.issubset(selection):
        fail("ADC requires channels, sample_times and reference_mv")
    channels = sequence(selection["channels"], "ADC channels")
    internal = getattr(provider, "ADC_INTERNAL_CHANNELS", {}).get(
        route["controller"], ())
    if selection["mode"] == "internal-scan":
        exact = route.get("required_options", {})
        internal = tuple(sequence(exact.get("channels", ()), "ADC internal route ranks"))
        if (route["pins"] or not internal or len(internal) > 16 or
                len(set(internal)) != len(internal) or
                tuple(channels) != internal or "sample_times" not in exact or
                tuple(sequence(selection["sample_times"], "ADC sample_times")) !=
                tuple(sequence(exact["sample_times"], "ADC internal route sample times"))):
            fail("Internal ADC requires its exact pad-free ordered sequence and sampling")
        for channel in internal:
            integer(channel, 0, 31, "ADC internal route channel")
    for channel in channels:
        integer(channel, 0, max((15, *internal)), "ADC channel")
    mapping = _pin_channels(route, provider)
    if mapping is None:
        fail("ADC controller/pin lacks a reviewed channel mapping")
    expected = {*mapping.values(), *internal}
    if not set(channels).issubset(expected) or not channels or len(channels) > 16:
        fail("ADC channel sequence differs from reviewed analog pins")
    samples = sequence(selection["sample_times"], "ADC sample_times")
    if len(samples) != len(channels):
        fail("ADC sample_times must match the channel sequence")
    for sample in samples:
        integer(sample, 0, 7, "ADC sample encoding")
    # SMPR stores one setting per physical channel, not one per sequence rank.
    # Repeating a channel is valid only with the same acquisition time.
    timings = {}
    for channel, sample in zip(channels, samples):
        if channel in timings and timings[channel] != sample:
            fail("ADC repeated channel requires one consistent sample time")
        timings[channel] = sample
    integer(selection["reference_mv"], 1, 3600, "ADC reference_mv")
    bits = selection.get("resolution_bits", 12)
    integer(bits, 6, 12, "ADC resolution_bits")
    supported = provider.LIMITS.get("adc_resolution_bits", (12,))
    if bits not in RESOLUTION_BITS or bits not in supported:
        fail("ADC resolution_bits lacks a maintained provider mode")
    selection["resolution_bits"] = bits
    shape = mode_traits("adc", selection["mode"])
    triggers = getattr(provider, "ADC_TRIGGERS", None)
    if shape.block_stream and shape.dma and triggers is not None:
        trigger = selection.get("trigger", "tim3-trgo")
        if type(trigger) is not str or trigger not in triggers:
            fail("ADC trigger lacks a reviewed independently owned timer event")
        selection["trigger"] = trigger
    elif "trigger" in selection:
        fail("ADC trigger requires a maintained timer-DMA mode")
    if (selection["mode"] in {"single-shot", "single-trigger-dma", "low-rate-scan"} and
            (selection["mode"] != "low-rate-scan") != (len(channels) == 1)):
        fail("ADC mode contradicts its reviewed channel count")
    if selection["mode"] in {"sequential-scan-dma", "circular-trigger-dma"} and (
            len(channels) < 2 or tuple(channels) != tuple(mapping.values())):
        fail("Sequential ADC requires all route channels once and in order")
    if selection["mode"] == "simultaneous-scan-dma" and (
            len(channels) != 2 or tuple(channels) != tuple(mapping.values()) or
            samples[0] != samples[1]):
        fail("Simultaneous ADC requires both route channels in order with equal sample times")
    if shape.irq and "irq_priority" not in selection:
        fail("ADC trigger-dma requires an explicit IRQ priority")
    if (not shape.irq and
            ({"irq_priority", "calls_os"} & selection.keys())):
        fail("Polling ADC has no IRQ options")


def selected_route(selection, route, provider):
    """Project admitted analog ranks to unique pads before resource claiming.

    The authored Board route remains the authorization boundary. Only selected
    physical channels acquire pins; repeated ranks never duplicate a lease.
    Other providers keep their existing exact route contract.
    """
    if route["kind"] == "adc_group":
        if provider.ADC_GROUP is None:
            fail("ADC group has no maintained provider")
        return provider.ADC_GROUP.selected_route(selection, route)
    if route["kind"] != "adc":
        return route
    mapping = _pin_channels(route, provider)
    if mapping is None:
        return route
    channels = frozenset(selection["channels"])
    resources = list(route.get("resources", ()))
    if "trigger" in selection:
        timer = provider.ADC_TRIGGERS[selection["trigger"]]
        resources += ["controller:" + timer, "timer:" + timer]
    return {**route, "resources": resources,
            "pins": [pin for pin in route["pins"]
                     if mapping[pin["pin"]] in channels]}


def group_trigger_resources(selection, provider):
    """Return category claims for the existing central resource ledger."""
    if provider.ADC_GROUP is None:
        fail("ADC group has no maintained provider")
    return provider.ADC_GROUP.trigger_resources(selection)


def resolve_group(selection, provider, *, part, clock, clock_plan):
    """Resolve maintained silicon facts from the existing assembly input set."""
    if provider.ADC_GROUP is None:
        fail("ADC group has no maintained provider")
    return provider.ADC_GROUP.resolve(selection, part=part, clock=clock,
                                      clock_plan=clock_plan)


def complete_triggers(selected, triggers):
    """Bind final trigger identities before the enclosing graph is frozen."""
    for item in selected:
        if item["kind"] == "adc_group" and item["trigger"] != "software":
            item["adc_group_resolution"]["trigger_identity"] = next(
                index + 1 for index, edge in enumerate(triggers.edges)
                if edge.target == item["id"] + ":adc")
        plan = item.get("adc_group_resolution", {})
        if "injected_timer" in plan:
            plan["injected_timer"]["trigger_identity"] = next(
                index + 1 for index, edge in enumerate(triggers.edges)
                if edge.target == item["id"] + ":injected")
