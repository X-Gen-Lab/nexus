# GD32F403 SPI0 single and quad phases

This software assembly selects the default AFIO mapping on PA2–PA7 with PA4 as active-low software CS. The 8 MHz APB2 clock supplies a 1 MHz mode-0, MSB-first bus. Each segment selects one or four lanes. The controller drives IO2 and IO3 high in single-lane phases and releases all four data pins before a quad read. A simulated command, address, dummy and returned payload exercise one continuous frame.

The GD32F403 User Manual Rev 3.3 gives the default pins in Table 8-9 (p146), the signals in Table 19-2 (p459), turnaround and final busy checks on pp467–469, and the SPI0-only QCTL register on p497. GD32F403xx Datasheet Rev 3.5 pin definition Tables 2-5 through 2-9 cover the five packages. Peer timing and electrical operation require a fitted board and a logic analyzer.
