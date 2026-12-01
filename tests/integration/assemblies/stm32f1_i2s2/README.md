# STM32F103ZE I2S software references

## Finite I2S2 master TX

This bare-metal fixture selects Philips I2S master TX on PB12 (WS), PB13
(CK), and PB15 (SD). It uses SPI2 and DMA1 channel 5 exclusively, with
stereo 16-bit halfwords and a single finite request. The typed factory
consumer checks the negotiated storage layout and nominal clock rate.

With HSI at its nominal 8 MHz, the divider is 8 and ODD is 0. The frame
rate is exactly 15,625 Hz in the configuration arithmetic. The 16,000 Hz
request therefore requires at least 23,438 ppm of nominal tolerance.
Oscillator error, electrical timing, and codec interoperability require
physical measurement.

The register model verifies DMA completion, the serializer tail,
timeouts and cancellation while retaining the caller's frame loan until
DMA, the interrupt, and the wire are idle.

## Finite I2S3 master TX

[`f103ze-i2s3.toml`](f103ze-i2s3.toml) uses the same Philips format, clock,
layout and finite transfer contract on PA15 (WS), PB3 (CK) and PB5 (SD).
The binding claims SPI3 and DMA2 channel 2, with its own interrupt vector.
Use a codec that accepts the actual frame rate. The software fixture leaves
codec wiring and electrical timing for physical verification.

The Board requires `debug_port = "swd-only"`. Starting the assembly releases
the JTAG pad assignments and keeps PA13/PA14 reserved for SWD. Stopping
restores the I2S pad and clock receipts. The debug mapping remains SWD-only
until system reset because AFIO MAPR cannot report its previous SWJ value.

## Staged I2S3 master TX blocks

[`f103ze-i2s3-tx-blocks.toml`](f103ze-i2s3-tx-blocks.toml) selects the same
I2S3 wiring and nominal 15,625 Hz stereo format. DMA2 channel 2 reads two
private 64-byte halves. The application supplies three 64-byte stream slots
and primes at least two complete blocks before starting. Keep a replacement
READY for each half boundary. Each DMA half contains 16 stereo frames.

The assembly budgets a maximum sample rate of 16,100 Hz and an observation
gap of 400 µs. Poll service within this interval. The IRQ and service paths
verify the inactive half before and after each refill. An empty queue or
an ambiguous DMA phase stops the session and reports bytes from confirmed
DMA half-completions.
Stop returns after the serializer, DMA channel, IRQ, and DMA addresses have
withdrawn. A busy stop keeps the session and outstanding loans live.

The independent consumer primes, refills and stops the block session using
the typed factory. Codec behavior, wire timing and sustained interrupt
latency remain unmeasured.

## Finite master RX

`f103ze-i2s2-rx.toml` selects Philips master RX with 16 stored bits in each
32-bit wire slot. PB12 and PB13 drive WS and CK. PB15 is a floating input.
DMA1 channel 4 receives every halfword except the final right-channel sample,
which the DMA completion IRQ reads only after observing the required clock
interval and verifying that I2SE has cleared. Consume the reported 16-bit
storage container through the public frame stream API.

The fixed effective divider is 15, giving a nominal 25,000/3 frames/s. The
8,000 Hz request uses a 41,667 ppm nominal tolerance. DS5792 specifies an
8–48 kHz audio range and factory HSI accuracy of −2% to +2.5% at 3.3 V. The
selected divider gives 8,166.7–8,541.7 frames/s over that source range.
A late IRQ or a clock, DMA, or serializer fault aborts the whole frame. The
owner retains the caller’s block until the serializer, DMA, interrupt and
addresses are retired. [DS5792 Rev 13, §2.3.21 and Table 25](https://www.st.com/resource/en/datasheet/stm32f103ze.pdf)
Verify the RXNE and clock-stop relationship, successful IRQ response budget,
board wiring and codec compatibility on physical hardware. This software
reference has no physical test result.

For the I2S3 route, keep asynchronous SWO trace disabled on PB3 in the
debugger. SW-DP on PA13/PA14 remains available. RM0008 Table 233 shows that
the trace selection can keep PB3 assigned to TRACESWO during SW-DP use.

## Staged master RX blocks

`f103ze-i2s2-rx-blocks.toml` uses the same pins, clock and Philips wire
format as finite RX. DMA1 channel 4 captures continuously into two private
64-byte halves. Each completed half contains 16 stereo frames. The driver
copies it to one of three caller-supplied slots in writable SRAM and
checks the DMA phase before and after the copy. Each slot must hold at
least 64 bytes. Completed blocks can remain borrowed across later DMA
cycles and session stop.

This assembly selects a maximum sample rate of 8,600 Hz and a maximum
service gap of 750 µs. Call `nx_audio_port_service` often enough to meet
that gap under worst-case clock and interrupt conditions. Service and the
DMA interrupt can each observe a boundary and copy the completed block.
A missed boundary, a full application pool or a transfer error records
loss and ends the session. The reported byte count preserves the prefix
published before the error.

Stopping resets the serializer and discards the in-progress frame. The
request remains borrowed until the DMA request, channel, interrupt and
addresses are withdrawn. The ARM consumer exercises the typed start,
acquire, release and stop calls. Physical capture timing and codec behavior
remain unmeasured.
