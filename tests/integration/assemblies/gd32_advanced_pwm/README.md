# GD32 TIMER0 complementary outputs with external break

The software reference selects PA8 for CH0, PA7 for CH0_ON and PA6 for BRKIN, all AF1. These pads are bonded on the 79 exact ordering codes in the six GD32F4xx device profiles. The assembly runs on IRC16M. The prescaler sets the counter tick. Deadtime uses the 16 MHz timer input directly. The driver accepts each exactly representable tDTS count from zero through 1008.

The reference starts with both outputs parked at their specified GPIO levels. PA6 has an internal pull toward the configured active break level. The default test image starts and stops the platform with output generation disabled. A logic-level bench must hold PA6 inactive before explicitly allowing the probe to start.

A valid break clears POEN in hardware. The interrupt records the fault and masks the break source. Stop withdraws both channel outputs. Clear requires an inactive BRKIN and checks BRKIF after acknowledgment. A separate start re-enables the pair. IRQ 24 also serves TIMER8. The driver refuses ownership while that timer has an enabled interrupt source. An independent gate driver, propagation delays, deadtime under load and a three-phase control loop require separate qualification.
