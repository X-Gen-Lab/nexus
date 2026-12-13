"""Independent measurement categories excluded from station smoke evidence."""

from tools.hil import power


# These describe observations, not firmware configuration or Board capabilities.
METRICS = {
    "cycles": ("cycles", ("dwt_snapshot",), True),
    "irq_latency": ("us", ("logic_analyzer", "hardware_timer"), False),
    "service_interval": ("us", ("monotonic_timestamp",), False),
    "stack_used_peak": (
        "bytes", ("freertos_high_water", "stack_watermark"), True),
    "throughput": ("bytes_per_s", ("wire_byte_counter",), False),
    "loss": ("count", ("receiver_event_counter",), True),
    "duration": ("s", ("monotonic_timestamp",), False),
}
LEGACY_METRICS = tuple(METRICS)
METRICS.update({name: (unit, (power.METHOD,), False)
                for name, (unit, _) in power.METRICS.items()})
