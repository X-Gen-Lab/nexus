"""Exact optional timer controllers and owned cold pin/vector/clock leases.

Idle levels are explicit assembly policy, not a claim about an output stage or
physical break circuit. Capture ring storage remains supplied by the caller.
"""
from dataclasses import dataclass

from tools.configure.providers.common import UINT32_MAX, fail, integer


@dataclass(frozen=True)
class TimerRoute:
    """One channel's complete physical route, distinct from controller facts."""

    channel: int
    pins: tuple


@dataclass(frozen=True)
class TimerBinding:
    """One maintained timer personality and its physical ownership facts."""

    kind: str
    controller: str
    vector: str
    irq: int
    clock_hz: int
    routes: tuple
    resources: tuple
    clock_profiles: tuple = ()

    def route(self, pins):
        return next((route for route in self.routes if route.pins == pins), None)


@dataclass(frozen=True)
class TimerPolicy:
    """Explicit family timer identities, pins, resources and clock facts."""

    bindings: tuple

    def binding(self, kind, controller):
        return next((item for item in self.bindings
                     if item.kind == kind and item.controller == controller), None)


KINDS = {"timer_capture", "advanced_pwm"}


def validate_encoder(selection, route):
    """Apply the public quadrature choices to the selected hardware route."""
    pins = route["pins"]
    if (len(pins) != 2 or tuple(pin["function"] for pin in pins) != ("ti1", "ti2") or
            pins[0]["pin"] == pins[1]["pin"]):
        fail("Encoder requires distinct reviewed TI1/TI2 pads")
    if selection.get("counting") not in ("x2-a", "x2-b", "x4"):
        fail("Encoder counting must select x2-a, x2-b or x4")
    for field in ("filter_a", "filter_b"):
        integer(selection.get(field), 0, 15, "Encoder " + field)
    for field in ("invert_a", "invert_b", "exclusive"):
        if type(selection.get(field)) is not bool:
            fail("Encoder " + field + " must be boolean")
    if not selection["exclusive"]:
        fail("Encoder requires an exclusive controller owner")


CAPTURE_FIELDS = {"tick_hz", "edge", "filter", "exclusive", "irq_priority", "calls_os"}
ADVANCED_FIELDS = {"tick_hz", "period_ticks", "deadtime_ticks", "break_active_high",
                   "idle_high", "idle_complement_high", "exclusive", "irq_priority", "calls_os"}


def validate_soc(soc, provider):
    for name, item in soc["controllers"].items():
        for kind in sorted(KINDS):
            modes = (item['modes'] if item['kind'] == kind else
                     item.get('interfaces', {}).get(kind))
            if modes is None:
                continue
            policy = getattr(provider, "TIMER_ADVANCED", None)
            facts = policy.binding(kind, name) if policy is not None else None
            mode = "edge-capture" if kind == "timer_capture" else "complementary-pwm"
            bindings = tuple(binding for binding in policy.bindings
                             if binding.controller == name) if policy else ()
            ordered = tuple(binding for binding in bindings
                            if binding.kind == item['kind']) + tuple(
                binding for binding in bindings if binding.kind != item['kind'])
            pins = list(dict.fromkeys(pin for binding in ordered
                                      for route in binding.routes
                                      for pin, _, _ in route.pins))
            vectors = sorted({(binding.irq, binding.vector) for binding in bindings})
            waveform = getattr(provider, "WAVEFORM", None)
            if waveform is not None:
                pins = list(dict.fromkeys((*pins, *waveform.extra_pins(name))))
            if (facts is None or name != facts.controller or modes != [mode] or
                    item["irq"] != [vector for _, vector in vectors] or
                    item.get("irq_numbers") != [irq for irq, _ in vectors] or
                    type(item.get("clock_hz")) is not int or item["clock_hz"] != facts.clock_hz or
                    item["pins"] != pins or
                    item.get("resources") != list(facts.resources)):
                fail("Timer controller, shared vector, clock or pin facts differ from the SDK")


def selected_hardware(route, hardware, provider):
    """Select IRQ ownership from the existing exact personality policy."""
    waveform = getattr(provider, "WAVEFORM", None)
    is_waveform = waveform is not None and route["kind"] in waveform.KINDS
    if is_waveform:
        irq = waveform.controllers[route["controller"]].get("controller_irq")
        if irq is False:
            return {**hardware, "irq": [], "irq_numbers": []}
        if irq is True:
            if len(hardware["irq"]) != 1:
                fail("Timer waveform requires one dedicated controller IRQ")
            return hardware
    policy = getattr(provider, 'TIMER_ADVANCED', None)
    if policy is None:
        return hardware
    if is_waveform:
        facts = policy.binding('advanced_pwm', route['controller'])
        if facts is None:
            return {**hardware, 'irq': [], 'irq_numbers': []}
    else:
        facts = policy.binding(route['kind'], route['controller'])
    if facts is None:
        facts = policy.binding(hardware['kind'], route['controller'])
    if facts is None:
        return hardware
    return {**hardware, 'irq': [facts.vector], 'irq_numbers': [facts.irq]}


def validate_selection(selection, route, provider, *, clock_plan=None):
    kind = route["kind"]
    fields = CAPTURE_FIELDS if kind == "timer_capture" else ADVANCED_FIELDS
    if not (fields - {"calls_os"}).issubset(selection):
        fail("Timer requires explicit clock, mode, safe policy, exclusive owner and IRQ")
    policy = getattr(provider, "TIMER_ADVANCED", None)
    facts = policy.binding(kind, route['controller']) if policy is not None else None
    actual = tuple((pin["pin"], pin["function"], pin.get("af")) for pin in route["pins"])
    if facts is None or facts.route(actual) is None:
        fail("Timer selection differs from the reviewed exclusive pad route")
    if facts.clock_profiles and (clock_plan is None or
                                 clock_plan["profile"] not in facts.clock_profiles):
        fail("Timer requires a reviewed clock profile")
    tick = integer(selection["tick_hz"], 1, context="Timer tick_hz")
    frequency = facts.clock_hz
    domain = getattr(provider, "timer_clock_domain", None)
    if clock_plan is not None and domain is not None:
        frequency = clock_plan["domains"][domain(route["controller"])]["nominal_hz"]
    if frequency % tick or not 1 <= frequency // tick <= 65536:
        fail("Timer tick_hz must exactly divide the selected clock within 16 bits")
    if type(selection["exclusive"]) is not bool or not selection["exclusive"]:
        fail("Timer requires an explicit exclusive controller owner")
    if kind == "timer_capture":
        if (type(selection["edge"]) is not str or
                selection["edge"] not in {"rising", "falling", "both"}):
            fail("Timer capture edge is not maintained")
        integer(selection["filter"], 0, 15, "Timer capture filter")
    else:
        integer(selection["period_ticks"], 1, 65535, "Timer period_ticks")
        deadtime = integer(selection["deadtime_ticks"], 0, 1008, "Timer deadtime")
        if not (deadtime <= 127 or
                128 <= deadtime <= 254 and deadtime % 2 == 0 or
                256 <= deadtime <= 504 and deadtime % 8 == 0 or
                512 <= deadtime <= 1008 and deadtime % 16 == 0):
            fail("Timer deadtime has no exact hardware encoding; rounding is forbidden")
        for key in ("break_active_high", "idle_high", "idle_complement_high"):
            if type(selection[key]) is not bool:
                fail("Timer safe polarity requires explicit boolean policy")


def validate_pwm_selection(selection, provider):
    """Require the explicit fixed PWM period, duty and source tick policy."""
    if not {"period_ticks", "duty_ticks", "tick_hz"}.issubset(selection):
        fail("PWM requires explicit period, duty and tick_hz")
    integer(selection["period_ticks"], 1, provider.LIMITS["pwm_period"],
            "PWM period")
    integer(selection["duty_ticks"], 0, selection["period_ticks"], "PWM duty")
    integer(selection["tick_hz"], 1, context="PWM tick_hz")


def lptim_selection_fields(selection, fields):
    """Add IRQ options only to the explicit interrupt-counter mode."""
    if selection["mode"] == "irq-counter16-oneshot":
        return fields | {"irq_priority", "calls_os"}
    return fields


def validate_lptim_selection(selection):
    """The selected low-power timer always requires an explicit tick rate."""
    integer(selection.get("tick_hz"), 1, UINT32_MAX, "LPTIM tick_hz")


def lptim_editor_schema(schema):
    """Complete this category through the sole authored schema composer."""
    schema["required"].append("tick_hz")
    schema["properties"]["tick_hz"] = {
        "type": "integer", "minimum": 1, "maximum": 4294967295}
