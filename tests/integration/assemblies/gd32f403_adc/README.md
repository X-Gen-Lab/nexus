# GD32F403ZET6 package-level ADC0 input

This bare-metal software reference samples PC0, package pin 26 on LQFP144,
at 12-bit resolution and a nominal reference of 3300 mV. IRC8 supplies APB2
at 8 MHz, divided by two for the ADC. 239.5 sampling clocks plus 12.5
conversion clocks correspond to 63 µs nominal time. The driver waits 14
ADC clocks after power-on before calibration and at least one ADC clock after
EOC before reading RDATA, as required by GD32F403 User Manual Rev3.3 chapter
12. Reference stability, external source impedance and accuracy need physical
measurement. This package has no assessed F403-specific errata document.
