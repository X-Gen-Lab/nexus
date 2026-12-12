# Three-phase TIMER0 modulation and external break

The logic-level reference uses PE9/PE8 for phase A, PE11/PE10 for phase B, PE13/PE12 for phase C and PE15 for BRKIN. Each timer output is paired with its hardware complement on AF1. A 16 MHz timer input and prescaler 15 give a one-microsecond carrier tick. The declared 16 tDTS deadtime therefore equals one carrier tick. The internal CH3 PWM1 reference produces a rising trigger at the selected sample comparison.

The public three-shunt modulation planner supplies all three edge-aligned pulse widths and one sampling instant. The firmware validates the edge offsets, phase coverage and event count. On an inactive break it stages the four comparisons as one group. A logic probe must explicitly allow output start. The assembly establishes the internal trigger signal. ADC acquisition, calibrated current feedback and full closed-loop motor operation require separate bindings.

Commit inhibits update events while writing and checking the four preload registers. Any failed partial write isolates the outputs and quarantines the group until cold close and reopen. A normal BRKIN instead clears POEN asynchronously. Stop disconnects all six sources, and clear rechecks the pin and break flag. A new complete frame and explicit start are required after a break.

The Port E route is bonded on 66 of the 79 exact ordering codes. Thirteen parts lack the complete tuple. No inverter, gate-driver polarity, physical deadtime, output skew or fault-to-disable delay was measured.
