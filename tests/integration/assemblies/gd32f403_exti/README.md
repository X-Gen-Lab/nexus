# GD32F403 GPIO edge events

The software fixture binds PB6 and PC9 on GD32F403ZET6. Each input owns one EXTI line and both use vector 23. The resolver test selects PB6 and PA9 on all 25 order codes and checks the complete interrupt pad set against each package. The synthetic board has no attached hardware.

The GD32F403 driver selects the GPIO source in AFIO_EXTISS, configures a floating or pulled input with GPIO_CTL0/CTL1 and sets OCTL only for a pull. A pin already driving an output is busy. A shared handler acknowledges its selected pending bits using W1C and leaves foreign bits intact. The hardware has one pending bit per line, so multiple edges can coalesce before dispatch. The recorded level and timestamp describe software service. Physical pulse rate, wake behavior and latency have not been measured.

GD32F403xx Datasheet Rev3.5 tables 2-5 through 2-9 describe the package pins. GD32F403 User Manual Rev3.3 chapter 7 describes the EXTI vectors and pending status. Table 8-1 and sections 8.5.11 through 8.5.14 describe GPIO input selection and AFIO external interrupt routing.
