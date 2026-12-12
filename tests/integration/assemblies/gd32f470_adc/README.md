# GD32F470ZGT6 ADC0 software reference

The bare-metal consumer reads one 12-bit unsigned value from PC0 (LQFP144
pin 26, ADC0 channel 10). The nominal VREFP is 3300 mV. The source impedance,
analog supply, package wiring, absolute accuracy and timing require physical
qualification. This assembly identifies the MCU pad only.

IRC16 supplies PCLK2 at 16 MHz. The independent ADC uses PCLK2/2 and 480
sampling clocks, giving 492 ADC clocks per nominal conversion. ADC0 warms up,
calibrates once per power-up and uses software triggering with no DMA or IRQ.
If the caller deadline expires, a confirmed powerdown aborts the conversion.
A subsequent sample recalibrates. If powerdown cannot be proved, stop must
complete before reuse. Recalibration is also required following a material
temperature or reference change (stop and restart the platform).

See GD32F470xx Datasheet Rev2.3 Tables 2-4 and 4-28, GD32F4xx User Manual
Rev3.5 chapter 14 and GD32F47x/F42x device limitations §§2.4.1–2.4.3.
