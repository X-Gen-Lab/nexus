---
id: reference.contracts.platform.execution-budgets
type: reference
audience: maintainer
source_language: en
---

(reference.contracts.platform.execution-budgets)=
# SoC and component execution budgets

The authored assembly and immutable resolved IR select exact controller modes,
capacities and clock profiles. This document explains how to review their
execution costs; it is not another capability registry or configuration input.
The [derived capability matrix](../../platforms/capabilities.md) owns the maintained
selection projection. Product scheduling and overload policy stay external.

## Work, time and completion

A finite work count is not a measured time bound. Bootstrap loops use explicit
poll limits because the monotonic clock may not yet exist. Runtime absolute
deadlines belong to the current boot clock domain. IRQ delay, DMA arbitration,
bus stalls, notification latency and service intervals require measurements for
the exact firmware and hardware under load.

Each selected mode must document its maximum IRQ work, task service work,
critical-section scope, caller storage and terminal predicate. A drain deadline
limits the period before quarantine; it never authorizes releasing borrowed
memory. The executor must keep calling service/recovery until hardware, IRQ,
queues and observers actually withdraw their references.

## Current mechanisms

| Mode family | Bounded work and progress | Final ownership condition |
|---|---|---|
| GPIO | Direct authorized register command; toggle requires serialized writers | External direct writers joined before pin release |
| UART IRQ bytes/events | Ordinary byte modes move at most one TX and one RX hardware byte per IRQ; reads copy one ring item per short critical section | Actual wire TC or reviewed reset abort, TX IRQ withdrawal and captured wake join |
| UART IRQ blocks | One hardware byte per IRQ; block acquisition/release is explicit | Last prefix published, hardware sources withdrawn and every consumer loan returned |
| UART finite TX DMA | One selected channel's terminal facts per IRQ; task service observes DMA and UART independently | DMA engine/source/link references off and actual UART wire completion before SETTLED |
| UART RX DMA idle/continuous and duplex | Selected bank/IDLE/error facts; caller supplies finite buffers/blocks and replacement capacity | Memory engine stopped and stable prefix/bank proven; RX loans and independent TX drain retained |
| SPI short polling | Per-call finite length and absolute deadline; no IRQ mode fallback | Both controller and endpoint retain ownership for the complete CS interval |
| SPI finite full-duplex DMA | Two selected engines; task service checks memory and shifter facts | Both DMA sources withdrawn, wire idle, then CS release and SETTLED |
| I2C polling | Finite message/byte count; reviewed ACK windows and bounded STOP work | STOP/master/line state satisfies the exact implementation contract |
| I2C IRQ/DMA messages | Shared V1 IRQ consumes at most two DATA bytes; DMA observes its selected direction | Protocol STOP, wire/master state and DMA/source withdrawal all succeed |
| ADC polling/trigger blocks | At most the configured scan per task-side rearm; finite block capacity | Trigger and conversion stopped, DMA actually disabled, then publication/reclaim |
| ADC continuous trigger blocks | Double-bank terminal facts and explicit replacement; no overwrite of borrowed blocks | Closed producer and DMA sources; all outstanding block loans returned |
| EXTI | Visit only selected line states in deterministic generated order; one queue fact per pending line | This line masked/acknowledged, active shared vector joined, wake withdrawn |
| PWM/advanced PWM | Fixed authorized channel/period operations and latched break state | Reviewed inactive output before timer ownership release |
| Timer capture | Finite selected channels and visible capture/overflow facts | Capture IRQ/source withdrawal before event storage release |
| Classic CAN | Three TX mailboxes; at most three initially queued frames per each of two RX FIFOs | Per-mailbox abort/terminal facts, INAK/RX drain and publisher join |
| USB device PIO on the DWC FS core | Each IRQ reads at most 8 RX headers and 320 payload words. If every OUT endpoint limits packets to 64 bytes or less, the payload bound drops to 128 words. Progress scans the selected endpoints. | Endpoint request drain, FIFO/source withdrawal, publisher join and clock release |
| Raw Ethernet/MDIO | Task progress bounded by selected descriptor counts; MDIO has an absolute deadline | Descriptor/DMA ownership withdrawn, IRQ publisher joined and every RX loan returned |
| Internal Flash | Finite reviewed physical operation and absolute deadline; geometry is chip-specific | Hardware busy cleared or explicit retained recovery responsibility |
| Watchdog | Finite enable/feed operation; enabling is irreversible | Stop never fabricates release of an active hardware watchdog |

The exact implementations and configured limits remain authoritative:

- UART: selected F4 `uart*.c` implementations. IRQ work and DMA completion
  remain bounded separately from task service and actual wire TC. No FIFO or
  linked-list DMA capability is inferred from another family's implementation.
- The finite SPI DMA drivers allow 700 microseconds for drain in
  `soc/stm32/stm32f1/drivers/spi/spi_dma.c`, 200 microseconds in
  `soc/stm32/stm32f4/drivers/spi/spi_dma.c` and 100 microseconds in
  `soc/gd32/gd32f4xx/drivers/spi/dma.c`. These software deadlines do not guarantee
  physical completion.
- I2C: `soc/stm32/common/i2c_v1_async/i2c_v1_async.c` and the SoC wrappers; V1 async drain allowance
  is 1,000 microseconds. Polling STOP has separate finite work.
- ADC/EXTI/timer: selected SoC driver and private state; scan, queue and channel
  limits come from resolved inputs or explicit caller storage.
- For CAN, USB and Ethernet, see `drivers/ip/bxcan/can_controller.c`,
  `drivers/ip/dwc_otg_device/usb_device_controller.c` and
  `drivers/ip/dwmac/eth_mac.c`. Cold admission checks polling and drain limits and
  selected capacities. IRQ notifications only prompt a check of the completion
  predicates.

## Component budgets

For each selected component, record the executor, maximum permitted service interval,
work per call and per IRQ, storage capacity, drain deadline and release condition.
Attribute device IRQ work to the selected provider. Mark a field inapplicable only
when the operation is absent. Keep unmeasured physical limits `unknown`. The
[component guide](../../../guides/component-porting.md) describes how to account for
caller storage and callbacks.

- BusOwner uses caller-supplied slots and one executor. Each service call handles at
  most one FIFO head or the active operation. The executor calls hardware start,
  cancel and service outside the metadata guard. Queue time consumes the original
  deadline. After stop closes admission, continue service until accepted requests
  reach `SETTLED`. Verify idle and join producers, the executor, wake publishers and
  observers before reclaiming storage. See
  `components/runtime/bus_owner/src/bus_owner.c` and
  `components/runtime/bus_owner/README.md`.
- The optional observer records the largest gap between valid service timestamps in
  `max_gap`, in microseconds
  (`components/runtime/owner_observer/src/owner_observer.c`). Compare that
  observation with a separately justified service limit. For block streams, include
  the worst delay until the FIFO release frontier advances and check target switching
  time separately using the [stream budget](../io/observation-recovery.md).
- Axis and CANopen check step intervals against `maximum_step_us`. CANopen also
  limits receive attempts per step with `receive_budget`. The motor and drive sampler
  check sample intervals against `maximum_gap_us`. Keep sampling, task scheduling and
  IRQ latency separate. See `components/control/axis/src/axis.c`,
  `components/protocols/canopen/src/canopen.c`,
  `components/control/motor/src/motor.c` and `components/control/drive/src/drive.c`.
- The I3C controller accepts one request at a time. Each service call offers at most
  `batch_bytes` bytes to the port. During drain it checks quiescence once per call.
  If quiescence is unconfirmed, the request remains `QUARANTINED` and the
  payload stays on loan. See
  `components/buses/i3c_controller/src/i3c_controller.c`.
- AT client and ESP-AT use `io_budget` to count individual copying read or write
  calls per service invocation. For lwIP, `receive_budget` limits acquired RX frames
  per call. Budget timers and callbacks separately. Retain outstanding TX and RX
  loans across failed MAC drain. See
  `components/protocols/at_client/src/at_client.c`,
  `components/devices/esp_at/src/esp_at.c` and
  `components/protocols/network/src/lwip_adapter.c`.
- Shell processes at most one input byte per step. The receive ISR or DMA path only
  publishes bytes. Budget synchronous command execution in the task. DiagnosticLog
  drains at most one event per call and retains one pending event if publication
  fails. See `components/services/shell/README.md`,
  `components/services/shell/src/shell.c` and
  `components/services/health/src/diagnostic_log.c`.
- LVGL accepts 0 to 1000 milliseconds of elapsed time per service call. Its absolute
  deadline cannot preempt rendering or callbacks. Account for the caller's workspace
  and draw buffer separately. The synchronous flush must end the tile loan before
  returning. See `components/ui/lvgl/src/lvgl.c` and `components/ui/lvgl/README.md`.

## Cost review and evidence

Keep the exact resolved configuration, compiler identity, flags, linked ELF/map,
resource budget and retention outputs together. Compare equivalent CPU/ABI,
backend, clock, memory layout and capacities. A source instruction count,
object-file size or different-capacity image cannot establish an equivalent
whole-image saving. Report Flash, static RAM, reservations and caller storage
separately. Disassembly is real tool output, not a cycle measurement.


For changed interrupt/concurrency behavior, GoogleTest/GoogleMock calls the real
production source with external register/CPU ports modeled. Record actual RED,
then GREEN; retain admission, loss ordering, cancel, quarantine, wake and instance
isolation regressions. ARM budget/retention verifies actual linking. Software
checks do not certify physical IRQ latency or DMA throughput.

No numerical maximum service interval is asserted without the selected producer
rate, storage, hardware and interference budget. External products must qualify
that interval and the resulting overload policy. A missed service deadline cannot
revoke an accepted request or block loan. Current physical measurements remain
not executed until an actual station records them.
