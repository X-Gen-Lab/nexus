"""Materialize package-reviewed ordinary GPIO routes for one exact ordering code."""
from collections.abc import Mapping

from tools.configure.providers.common import fail, sequence
from tools.configure.validation import obj, text, unique


def expand(policy, soc, part, provider):
    obj(policy, {"modes", "pinmux", "exclude", "source"}, {"interrupt_lines"}, "GPIO pad routes")
    modes = sequence(policy["modes"], "ordinary GPIO directions")
    if not modes or any(mode not in ("input", "output") for mode in modes):
        fail("GPIO pad routes require maintained input or output directions")
    unique(modes, "ordinary GPIO directions")
    source = text(policy["source"], "GPIO pad evidence")
    selector = obj(policy["pinmux"], provider.PINMUX_POLICY.pin_fields, (), "GPIO pinmux")
    provider.PINMUX_POLICY.alternate(selector, "GPIO pad selector")

    pads = getattr(provider, "PAD_FACTS", {})
    devices = {variant.get("device") for variant in soc["variants"].values()}
    variant = soc["variants"][part]
    excluded = set()
    for rule in sequence(policy["exclude"], "GPIO pad exclusions"):
        obj(rule, {"pins", "reason"}, {"devices"}, "GPIO pad exclusion")
        names = sequence(rule["pins"], "excluded GPIO pads")
        if not names or any(not isinstance(pin, str) or pin not in pads for pin in names):
            fail("Excluded GPIO pad requires declared coordinates")
        unique(names, "excluded GPIO pads")
        text(rule["reason"], "GPIO exclusion reason")
        if "devices" in rule:
            selectors = sequence(rule["devices"], "GPIO exclusion devices")
            if not selectors or any(not isinstance(device, str) or device not in devices
                                    for device in selectors):
                fail("GPIO exclusion refers to an unknown device")
            unique(selectors, "GPIO exclusion devices")
            if variant.get("device") not in selectors:
                continue
        excluded.update(names)

    lines = sequence(policy.get("interrupt_lines", ()), "GPIO interrupt line controllers")
    if any(not isinstance(name, str) or name not in soc["controllers"] or
           soc["controllers"][name]["kind"] != "exti" for name in lines):
        fail("GPIO interrupt route requires a reviewed EXTI controller per line")
    unique(lines, "GPIO interrupt line controllers")

    routes = []
    for pin in variant.get("pins", ()):
        if pin in excluded or pin not in pads:
            continue
        bank = pads[pin]["registers"]
        controller = soc["controllers"].get(bank)
        if (not isinstance(controller, Mapping) or controller["kind"] != "gpio"
                or pin not in controller["pins"]):
            continue
        directions = [mode for mode in modes if mode in controller["modes"]]
        if directions:
            routes.append({"id": "pad-" + pin.lower(), "variants": [part],
                           "controller": bank, "kind": "gpio", "modes": directions,
                           "pins": [{"pin": pin, "function": "gpio", **selector}],
                           "source": source})
        number = pads[pin]["number"]
        if number < len(lines):
            line = soc["controllers"][lines[number]]
            if pin in line["pins"] and "edge-event" in line["modes"]:
                routes.append({"id": "exti-" + pin.lower(), "variants": [part],
                               "controller": lines[number], "kind": "exti",
                               "modes": ["edge-event"],
                               "pins": [{"pin": pin, "function": "exti", **selector}],
                               "source": source})
    return routes
