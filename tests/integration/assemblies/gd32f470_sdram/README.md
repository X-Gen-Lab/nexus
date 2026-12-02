# GD32F470 Liangshan SDRAM

Build the public consumer with the named board's
`boards/gd32f470_liangshan/assemblies/sdram.toml`. The hardware selection
requires the F470ZGT6 product and U2 W9825G6KH-6I wired as the published
JLCPCB-001 core V0.1 circuit. The MCU change was published separately. The
installed PCB revision and electrical behavior remain unobserved.
[Board schematic](https://www.szlcsc.com/info/14439.html) ·
[Manufacturer's MCU change](https://wiki.lckfb.com/zh-hans/lspi/question/)

EXMC device 0 maps 32 MiB at 0xC0000000. A14/A15 drive BA0/BA1, PC2
drives SDNE0, PC3 drives SDCKE0, and PC0 drives SDNWE. CAS3 and the
240 MHz HCLK/3 clock give 80 MHz SDCLK. Winbond section 7.1 requires 200 µs
with DQM and CKE high, all-bank precharge, eight refreshes and a mode load.
Section 9.5 gives 64 ms per 8192 rows for -6I. GD32F4xx UM Rev3.5 section
25.4.3 gives ARINTV = 625 − 20 = 605. The immutable cycle minima for LMRD,
XSRD, RASD, ARFD, WRD, RPD and RCD are 2, 6, 4, 6, 2, 2 and 2 at this clock.
GD32F47x/F42x erratum 2.12.1 restricts A10 ownership. The CPU window claims
the entire EXMC, including the shared refresh counter.
[Winbond Rev A04](https://datasheet.lcsc.com/lcsc/1811101710_Winbond-Elec-W9825G6KH-6I_C97572.pdf)

The example borrows the whole window, saves and writes 26 halfwords, checks
address aliases, restores the saved values and joins the loan before stop.
The 32 MiB window supplies runtime CPU data access. Static data, stacks and the
heap use their existing internal budgets. The controller, window face and
application scratch disappear when SDRAM is unselected. A frozen clock or
unconfirmed command retains cleanup ownership. A physical run should record
PCB and chip markings, the rail ramp, DQM/CKE/SDCLK and control waveforms,
walking addresses and retention over the temperature and supply range.
