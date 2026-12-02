"""Cross-domain selection checks above the leaf provider contracts."""

from collections.abc import Mapping

from tools.configure import usb_pma
from tools.configure.contracts import CONTROLLER_CONTRACTS
from tools.configure.providers.common import (
    UINT32_MAX, cpu_abi, fail, integer, mode_traits, route_dma)


def validate_clock_profiles(soc, provider):
    """Fixed cold implementations accept only their exact reviewed clock tuple."""
    if provider.MODEL:
        return
    supported = provider.CLOCK_PROFILES
    actual = soc["clock_profiles"]
    if set(actual) != set(supported):
        fail("Clock profile identity differs from the fixed cold implementation")
    for name, expected in supported.items():
        provider.clock_plan(name, actual[name])
        if provider.normalize_clock(actual[name]) != provider.normalize_clock(expected):
            fail(f"Clock profile differs from the fixed cold implementation: {name}")



def validate_interrupt_profile(profile, provider):
    """Bind the resolved CPU once to the exact provider's maintained port."""
    if cpu_abi(profile.cpu) != provider.CPU_ABI:
        fail("FreeRTOS kernel CPU ABI differs from the selected SoC")
    if (profile.backend == "freertos" and
            profile.irq.kernel_port != provider.FREERTOS_PORT):
        fail(f"Unmaintained FreeRTOS port: {provider.FREERTOS_PORT}")
    return profile.irq



def validate_selection(selection, route, provider, ram_size, *, clock=None,
                       clock_plan=None):
    """One maintained mode has one bounded, explicit configuration contract."""
    kind = route["kind"]
    contract = CONTROLLER_CONTRACTS.get(kind)
    fields = contract.selected_fields if contract is not None else frozenset()
    if kind == "lptim":
        from tools.configure import timer_advanced
        fields = timer_advanced.lptim_selection_fields(selection, fields)
    unknown = selection.keys() - {"id", "binding", "mode"} - fields
    if contract is None or unknown:
        fail(f"Unsupported {kind} configuration fields: {sorted(unknown)}")
    if kind == "block":
        from tools.configure.policies.selection import validate_block_options
        validate_block_options(selection)
    electrical = {"pull", "output_type"} & selection.keys()
    if kind != "block" and "speed" in selection:
        electrical.add("speed")
    if electrical:
        consumed = getattr(provider, "pin_option_fields", None)
        maintained = (getattr(provider, "PIN_ELECTRICAL", False) or
                      (consumed is not None and
                       electrical <= consumed(kind, selection["mode"], route["controller"], selection)))
        if kind not in {"gpio", "exti"} or not maintained or selection["mode"] == "named-states":
            fail("Selected provider does not maintain these electrical options")
        for field, choices in (("pull", {"none", "up", "down"}),
                               ("output_type", {"push-pull", "open-drain"})):
            if field in selection and (
                    type(selection[field]) is not str or
                    selection[field] not in choices):
                fail(f"Unsupported {kind} {field}")
        if "output_type" in selection and selection["mode"] != "output":
            fail("GPIO output_type requires output mode")
    if kind == "gpio":
        from tools.configure import gpio_electrical
        gpio_electrical.validate_speed(selection, route)
    if kind == "lptim":
        timer_advanced.validate_lptim_selection(selection)
    if kind == "i2c_target":
        from tools.configure import i2c_target
        i2c_target.validate(selection, route)
    if kind == "rtc":
        from tools.configure import rtc
        rtc.validate_selection(selection)
    if kind in {"timer_capture", "advanced_pwm"}:
        from tools.configure import timer_advanced
        timer_advanced.validate_selection(selection, route, provider,
                                           clock_plan=clock_plan)
    elif kind in {"eth", "eth_frames"}:
        from tools.configure import ethernet
        ethernet.validate_selection(selection, route, provider, ram_size)
    elif kind == "usb_device":
        from tools.configure import usb_device
        usb_device.validate_selection(selection, route, provider, ram_size)
    elif kind == "usb_host":
        from tools.configure import usb_host
        usb_host.validate_selection(selection, route, provider)
    elif kind == "can":
        from tools.configure import can
        from tools.configure.ir import ClockPlanIR
        plan = (ClockPlanIR.from_validated(clock_plan)
                if isinstance(clock_plan, Mapping) else clock_plan)
        selected_clock = provider.controller_clock_domain(plan, route["controller"])
        can.validate_selection(selection, provider, ram_size,
                               clock_hz=selected_clock.nominal_hz)
    elif kind == "cec":
        integer(selection.get("logical_address"), 0, 14, "CEC logical address")
        if "irq_priority" not in selection:
            fail("CEC requires an explicit IRQ priority")
        if selection.get("calls_os", False):
            fail("CEC IRQ cannot call the OS")
    elif kind == "uart":
        from tools.configure import uart_formats
        uart_formats.validate_selection(selection, route, provider, ram_size)
    elif kind == "spi":
        from tools.configure import spi_frames
        spi_frames.validate(selection, route, provider)
    elif kind == "exti":
        from tools.configure import exti
        exti.validate_selection(selection, ram_size)
    elif kind == "pwm":
        from tools.configure import timer_advanced
        timer_advanced.validate_pwm_selection(selection, provider)
    elif kind == "adc":
        from tools.configure import adc
        adc.validate_selection(selection, route, provider)
    elif kind == "dac":
        from tools.configure import dac
        dac.validate_selection(selection, route, provider)
    elif kind == "watchdog":
        if selection["mode"] not in {"window", "window-early-warning"} and "window_ticks" in selection:
            fail("window_ticks requires the window watchdog mode")
        if selection["mode"] == "window-early-warning":
            if "irq_priority" not in selection or selection.get("calls_os", False):
                fail("Window watchdog warning requires an explicit non-OS IRQ priority")
        elif {"irq_priority", "calls_os"} & selection.keys():
            fail("Polling watchdog has no IRQ options")
    elif kind == "i2c":
        from tools.configure import i2c_timing_selection
        i2c_timing_selection.validate_selection(selection, provider)
    provider.validate_selection(selection, route)


def validate_controller_execution(selection, route, hardware, *, irq_profile,
                                  kernel_profile, host):
    """Check local execution options before graph resources are acquired."""
    mode = selection["mode"]
    for numeric in {"rx_capacity", "baud", "max_hz", "event_capacity",
                    "period_ticks", "sample_cycles", "timeout_ms"} & (
                        selection.keys()):
        integer(selection[numeric], 1, context=numeric)
    if "duty_ticks" in selection:
        integer(selection["duty_ticks"], 0, context="duty ticks")
        if selection["duty_ticks"] > selection.get("period_ticks", 0):
            fail("PWM duty exceeds period")
    if "irq_priority" in selection:
        integer(selection["irq_priority"], 0,
                irq_profile.maximum_priority, "IRQ priority")
    if (route["kind"] == "spi" and mode in {"short-poll", "multiline-poll"} and
            ({"irq_priority", "calls_os"} & selection.keys())):
        fail("Polling SPI has no IRQ options")
    if (route["kind"] == "spi" and mode_traits("spi", mode).dma and
            "irq_priority" not in selection):
        fail("DMA SPI requires an explicit IRQ priority")
    if "calls_os" in selection and type(selection["calls_os"]) is not bool:
        fail("calls_os must be boolean")
    if selection.get("calls_os", False) and (
            kernel_profile is None or host or
            kernel_profile.kernel_policy == "none" or
            selection.get("irq_priority", 0) < irq_profile.syscall_priority):
        fail("OS-calling ISR violates the selected kernel syscall ceiling")
    if selection.get("max_hz", 0) > hardware.get("max_hz", UINT32_MAX):
        fail("Controller speed exceeds maintained limit")


def normalize_controller(selection, route, binding, hardware, provider, *,
                         clock, clock_plan, clock_profile, pin_states, traits):
    """Complete category fields in a graph-local validation draft.

    Typed timing decisions remain intact. This mutable draft is consumed by
    the enclosing graph and never published as a second configuration result.
    """
    mode = selection["mode"]
    if route["kind"] == "pwm_adc":
        policy = getattr(provider, "COUPLED_IO", None)
        if policy is None:
            fail("Selected provider has no coupled I/O clock policy")
        policy.validate_clock(selection, route, clock, clock_plan)
    if route["kind"] in {"display", "image"}:
        policy = getattr(provider, "EXTERNAL_BUS", None)
        if policy is None:
            fail("Selected provider has no graphics clock policy")
        policy.validate_graphics_clock(selection, route, clock_plan)
    if route["kind"] in {"usb_device", "usb_host"}:
        from tools.configure import usb_host
        if selection["mode"] in usb_pma.MODES:
            usb_pma.resolve_clock(provider, route["controller"], clock)
        else:
            usb_host.validate_clock(route["controller"], clock["core_hz"],
                provider=provider, kind=route["kind"], mode=selection["mode"])
    resolved_timing = None
    if route["kind"] == "uart" and selection["mode"] == "irq-wire":
        from tools.configure import uart_wires
        uart_wires.validate_clock(selection, route, clock, provider)
    if route["kind"] == "spi":
        from tools.configure import spi_frames
        spi_frames.validate_clock(selection, route, clock, provider)
    if route["kind"] == "i2c":
        from tools.configure import i2c_timing_selection
        resolved_timing = i2c_timing_selection.resolve(
            selection, clock, provider, clock_plan=clock_plan)
    from tools.configure import stream_profiles
    resolved_stream = stream_profiles.resolve(
        selection, route["kind"], provider, controller=route["controller"])
    result = {
        **selection, "controller": route["controller"],
        "kind": route["kind"], "route": route["id"],
        "pins": route["pins"],
        "initial": (selection["initial"]
                    if route["kind"] == "rtc" and "initial" in selection
                    else binding.get("initial", 0)),
        "mask": binding.get("mask", 0),
        **({"pin_state_resolution": pin_states}
           if pin_states is not None else {}),
        **({"dma": route_dma(route, mode)} if traits.dma else {}),
        **({"timing_resolution": resolved_timing}
           if resolved_timing is not None else {}),
        **({"stream_resolution": resolved_stream}
           if resolved_stream is not None else {}),
        **({"can_irqs": hardware["irq"]} if route["kind"] == "can" else {})}
    if route["kind"] == "usb_device" and mode in usb_pma.MODES:
        policy = usb_pma.selected(provider, route["controller"])
        result["pma_layout"] = policy.layout
        if mode in usb_pma.EP1_TRANSFERS:
            result["ep1_layout"] = policy.ep1_layout
        if mode == usb_pma.NOTIFY:
            result["ep2_layout"] = policy.ep2_layout
    if route["kind"] == "flash" and hasattr(provider, "binding"):
        limits = provider.binding("flash", mode, route["controller"]).limits
        bounds = limits.get("route_supply_mv")
        if bounds is not None:
            result["route_supply_mv"] = integer(binding.get("supply_mv"), *bounds,
                                                context="Board route supply (mV)")
    if route["kind"] in {"capture", "audio"}:
        resolver = getattr(provider, "capture_audio_fields", None)
        if resolver is None:
            fail("Selected provider has no camera/audio owner")
        result.update(resolver(selection, route, clock, clock_plan))
    if route["kind"] in {"pwm_group", "timer_pulse", "timer_sequence"}:
        policy = getattr(provider, "WAVEFORM", None)
        if policy is None:
            fail("Selected provider has no timer waveform policy")
        result["waveform_resolution"] = policy.resolve_fields(selection, route, clock)
    if route["kind"] == "can_fd":
        result["message_ram_words"] = hardware["message_ram_words"]
    if route["kind"] == "pwm_adc" and mode == "injected-control":
        result["interface_kind"] = "pwm_adc_loop"
    if route["kind"] == "pwm_adc" and mode == "injected-power-stage":
        result["interface_kind"] = "power_stage"
        result.update(provider.COUPLED_IO.resolve_fields(selection, route, clock_plan))
    from tools.configure import gpio_electrical
    gpio_electrical.require_selection(result, binding)
    return result
