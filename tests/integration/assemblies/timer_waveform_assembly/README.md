# Timer waveform ARM contract

These C11 consumers retain the exact generated factory face, shared operations,
private context and Platform lifecycle for STM32F407VE/ZG. The Board packages
explicitly describe silicon routes only. They establish no PCB connections,
break circuit, electrical idle levels or measured waveform/DMA timing.

Group updates, pulses and finite DMA sequences select separate personalities of
one physical timer. TIM2 remains the Core timebase. Synchronization uses only
reviewed internal trigger connections; callers arm slaves before enabling the
selected master. A declared DMA bus budget is conditional and requires hardware
measurement. Physical HIL remains `not_executed`.

`ve-peers.toml` selects new TIM8 and IRQ-free TIM12 group owners together. Its
consumer commits and starts both, stops TIM12 and checks that TIM8 remains
running before Platform withdrawal. Host MMIO tests execute that isolation;
the ARM consumer is linked and budgeted, without physical execution. The old
`complementary-pwm` cold owner retains its separate TIM9/TIM12 peer restriction.

The F103 software references use the same finite two-row DMA consumer.
[F103RB](f103rb-sequence.toml) selects TIM1 CH1 on PA8 and DMA1 channel 5.
[F103ZE](f103ze-sequence.toml) selects TIM8 CH1 on PC6 and DMA2 channel 1
with IRQ56. Both use HSI8 and a 1 MHz timer counter. TIM8 has a fixed pad
route. Only the selected DMA channel interrupts, and the owner polls the
timer's update flag to observe the application and full period of the final
row. The source stays borrowed through that observation and DMA, IRQ and
address withdrawal. Both profiles park CH1 low and keep CH2 through CH4,
complementary outputs, and automatic output enable disabled.

The F103ZE logic-load fixture declares 128 HCLK cycles for six halfword
beats. Worst-case arbitration with DMA1 and CPU traffic and the observed
pin waveform still require physical measurement.
