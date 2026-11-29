# STM32F103ZE I2S2 software reference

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

## Finite master RX

`f103ze-i2s2-rx.toml` selects Philips master RX with 16 stored bits in each
32-bit wire slot. PB12 and PB13 drive WS and CK. PB15 is a floating input.
DMA1 channel 4 receives every halfword except the final right-channel sample,
which the DMA completion IRQ reads only after observing the required clock
interval and verifying that I2SE has cleared. Consume the reported 16-bit
storage container through the public frame stream API.

The fixed nominal BCLK is 500 kHz, giving 7,812.5 frames/s. A late IRQ or a
clock, DMA, or serializer fault aborts the whole frame. The owner retains the
caller’s block until the serializer, DMA, interrupt and addresses are retired.
Verify the RXNE and clock-stop relationship, successful IRQ response budget,
board wiring and codec compatibility on physical hardware. This software
reference has no physical test result.
