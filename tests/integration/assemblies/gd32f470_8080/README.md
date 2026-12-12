# GD32F470ZGT6 16-bit 8080 display software reference

This socket connects an ILI9341 in 8080-I mode, IM[3:0] = 0001. Connect D[15:0], RD, WR, CS and D/CX to the selected 20 AF12 pads. The product owns the 3.3 V supplies, interface straps, hardware reset and backlight. This is an independent software reference with no identified PCB or electrical capture.

**Addressing.** EXMC bank0 region2 uses active-low NE2 on PG10. A 16-bit bus maps AHB byte address bit 17 to external A16 on PD11. A command is a single halfword at 0x68000000. Each data word reads or writes the same 0x68020000 halfword. GD32F4xx UM Rev3.5 §25.3.3–25.3.4 and Figs. 25-9/25-10 define the address mapping and asynchronous Mode A transactions.

The transport accepts read results in primary SRAM. Writes may also source data from the linked Flash image. The count and completion output are checked before each transfer; device memory and unselected RAM ranges are refused.

**Timing.** HCLK = 16 MHz gives 62.5 ns per cycle. The reviewed read configuration uses ASET=8, DSET=8 (500 ns each), and the write configuration uses WASET=3, WDSET=3 (187.5 ns each), with no hardware WAIT, burst or address multiplexing. ILI9341 v1.11 §18.3.1 calls for ≥160 ns ID-read cycles, ≥450 ns frame-memory reads and ≥66 ns writes. Actual pad levels, transition times and loaded bus waveforms need physical measurement. [ILI9341 specification](https://cdn-shop.adafruit.com/datasheets/ILI9341.pdf)

The public ILI9341 component reads ID4, applies its reset and sleep-out intervals, writes four RGB565 pixels through the settled halfword port and sends display-off before the bank closes. Successful writes count completed bus transfers. Pixel visibility and optical output require a panel.
