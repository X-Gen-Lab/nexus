# GD32F470ZGT6 asynchronous SRAM reference

This software assembly wires one 3.3 V IS61WV51216BLL-10MLI (512K × 16)
to GD32F470ZGT6 LQFP144. The top address line A18 selects the last half of
the 1 MiB device. Byte address bit 1 drives A0. PG10 selects EXMC bank 0
region 2 at 0x68000000. A0–A18, D0–D15, NOE, NWE and both byte enables
use AF12. The exact 40-pad mapping is in the endpoint route. The physical
design requires /CE inactive during reset and pad handover, separate
address and data lines, common supplies and appropriate local decoupling.

IRC16 with undivided HCLK gives a nominal 62.5 ns period. In asynchronous
Mode 1 the controller shares read/write timing, has no external WAIT, and
uses ASET 1 and DSET 3. At nominal clock the address phase is 62.5 ns and
the data phase is 187.5 ns. AHLD and BUSLAT do not extend either phase in
Mode 1. The selected -10 part specifies 10 ns random read and write cycles,
10 ns maximum address access and an 8 ns minimum WE pulse with OE high.
Qualify address setup, data setup/hold, OE/WE pulse widths and inter-device
turnaround on the actual PCB at its voltage, load and temperature.

Startup objects and the C stack occupy internal SRAM. The consumer borrows
one CPU window, reads the first and final halfwords, and releases it before
stopping. Direct users must join before releasing their original lease.
The single-device contract holds EXMC exclusively and checks for active
SDRAM refresh and other enabled banks before enabling NE2. It supports
neither MPU remapping nor a wait pin. Verify all 19 address lines, both
byte lanes, data retention, pin timings and reset handover on a wired PCB.
Physical qualification is pending.

Sources are GD32F470xx datasheet Rev2.3 Table 2-4 and the D through G AF
tables, GD32F4xx User Manual Rev3.5 Fig. 25-3, Table 25-7 and
§25.4.1, and Device limitations of GD32F47x/F42x Rev1.7 §2.12.1.
[ISSI SRAM datasheet RevF](https://www.issi.com/WW/pdf/61-64WV51216.pdf)


The same AF12 bus is exposed on the eight reviewed package variants below.
All 40 pad functions were checked against each package pin table. PG10 is
pin 125 on LQFP144 and ball B10 on BGA176. The included assembly selects
the F470ZGT6. An external application may select one of the other exact
orderings with the same single-device wiring and IRC16 clock policy.

| Series and datasheet | BGA176 ordering count | LQFP144 ordering count | Package pin tables | Port D–G AF tables |
| --- | ---: | ---: | --- | --- |
| GD32F407 Rev3.1 | 3 | 3 | 2-4, 2-5 | 2-12 through 2-15 |
| GD32F427 Rev2.0 | 3 | 3 | 2-4, 2-5 | 2-12 through 2-15 |
| GD32F450 Rev3.0 | 3 | 4 | 2-3, 2-4 | 2-9 through 2-12 |
| GD32F470 Rev2.3 | 3 | 5 | 2-3, 2-4 | 2-10 through 2-13 |

F405 and F425 have no documented EXMC interface. Smaller packages in
the four listed series lack the complete selected 40-signal route. F403
uses its own external memory controller and firmware library. These parts
have no route to this particular window in this reference.

## EXMC access modes

| Memory access | Owner and qualification boundary |
| --- | --- |
| Nonmultiplexed asynchronous SRAM | This CPU lease owns only NOR/PSRAM bank 0 region 2 and its forty AF12 signals. |
| NOR flash or multiplexed SRAM/PSRAM | Requires the selected memory's command protocol, address latch, timing mode and safe withdrawal. The SRAM lease exposes none of those operations. UM §25.3.4. |
| Synchronous burst PSRAM or NOR | Needs a reviewed clocked mode, wait, latency and burst length for the fitted device. UM §25.3.4. |
| 8080-style parallel LCD | Needs an exact command/data address select, a display-specific consumer and panel timing. A RAM byte range cannot describe that interface. |
| NAND flash | Needs CE/ALE/CLE and ready/busy, ECC sizing, OOB layout, bad-block policy and bounded program/erase ownership for a specific NAND. UM §25.3.5. |
| PC Card | Needs its own common, attribute and I/O windows and bus-width/timing policy. UM §25.3.5. |
| SDRAM | Needs fitted bank geometry, command initialization, refresh and idle/power sequencing before use. A10 sharing is subject to the selected series errata. UM §25.3.6. |
| SPI/QPI/SQPI PSRAM | Needs the selected part's serial command mode, latency and sampling controls on a device that implements this controller. UM §§25.3.4 and 25.4.4. |
