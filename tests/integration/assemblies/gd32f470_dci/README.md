# GD32F470ZGT6 8-bit externally synchronized RAW snapshot

The reference uses a separately powered external 3.3 V-compatible source providing rising-edge PIXCLK up to 1 MHz, horizontal and vertical sync and eight data signals. The example expects eight lines of eight one-byte samples. MCU hardware provides no image dimension metadata. An actual source must provide the declared geometry and blanking levels. No camera type, SCCB/I²C address, sensor supply or master clock is assumed. The software board has no recorded physical revision or observed frames.

| Signal | MCU pad / LQFP144 pin |
| --- | --- |
| PIXCLK, HSYNC, VSYNC | PA6/42, PA4/40, PB7/137 |
| D0, D1, D2, D3 | PC6/96, PC7/97, PC8/98, PC9/99 |
| D4, D5, D6, D7 | PC11/112, PB6/136, PB8/139, PB9/140 |

All eleven pads use AF13. The F470 data sheet specifies a maximum PIXCLK of 96 MHz and PIXCLK/HCLK ≤ 0.4, 30–70% clock duty, data setup/hold of 2.5/1 ns and sync setup/hold of 2/0.5 ns. The software reference runs the MCU from IRC16 and selects a 1 MHz source ceiling. The source must meet the electrical specifications at the pads. [GD32F470 datasheet Rev2.3, pin definitions pp. 32–38, AF table and DCI characteristics p. 112](https://www.gd32mcu.com/data/documents/datasheet/GD32F470xx_Datasheet_Rev2.3.pdf#page=112)

DCI at 0x50050000 packs four 8-bit samples into a little-endian DMA word. Non-JPEG end of line pads a partial word. The public RAW layout therefore selects one tightly packed plane with whole words per line. DMA1 channel 1 request 1 copies DCI_DATA at offset 0x28 to writable system SRAM. IRQ78 reports DCI events and IRQ57 reports the DMA channel. The peripheral also offers DMA1 channel 7 request 1. The example binds channel 1. The MCU's 0x10000000 TCM is outside the DMA memory map. [GD32F4xx UM Rev3.5, table 10-3 p. 203 and §§22.5.3–22.5.5 pp. 622–624](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf#page=622)

The owner publishes only after end-of-frame, DMA full transfer, CAP clear, empty pixel FIFO, disabled channel, detached interrupts and cleared DMA addresses. A short source, overrun, late channel write, busy IRQ or clock loss keeps the request and producer slot under the driver's ownership until withdrawal succeeds. Recovery may reset DCI after withdrawing DMA and both interrupts. It preserves the shared DMA controller. The RAW assembly captures one frame per request.

## JPEG snapshot

The separate JPEG fixture selects an external compressed byte source with hardware sync. It uses the same direct DMA connection and one bounded stream slot. The documented end-of-frame padding can add zero to three storage bytes. The consumer reports the word-aligned valid storage prefix. Exact JPEG codestream length and decoding belong to a parser. A short compressed frame may leave a nonzero DMA counter; software waits for the camera FIFO to empty, disables the channel, observes the final count and then joins both IRQs and addresses. Exhausting capacity while the source has more words, a zero-byte frame and any transfer exception produce no block. [UM §§10.5.1, 22.5.1 and 22.5.5](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf#page=623)

## Finite frame sessions

The RAW and JPEG frame assemblies use the public finite-session request. Each frame uses the selected snapshot format, fully withdraws the camera and DMA, and publishes one independent stream block. The example consumes three frames through one slot. If the consumer retains its loan, the camera stays idle and the finite deadline keeps running. A timeout or cancellation reports the exact count already published. Closing the controller leaves READY and BORROWED frames with their original consumer. Gaps between snapshots are part of this interface.

## Continuous RAW and JPEG storage blocks

The two block fixtures select GD32 DMA switch-buffer mode. DMA alternates M0 and M1 at each complete 32-bit block. Only the inactive address is writable. The provider reserves a third free loan, installs it in the inactive register and checks the selected bank, address, time bound and actual pending flags before publishing the detached block. A missing replacement, ambiguous bank change or exceeded service interval reports loss and begins withdrawal. READY and BORROWED blocks remain valid through stop. The output is a stream of opaque storage words. It carries no image boundary or exact compressed-byte count. [GD32F4xx UM Rev3.5 §§10.4.5, 10.5.1 and 22.5.5](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf#page=210)

The reference consumer uses four 256-byte slots, an external source bounded to 100 kHz and a 100 µs service bound. Admission reserves 44 bytes for the DCI packer/FIFO, the DMA FIFO and both AHB ports. It allows up to four packed storage bytes per source clock to cover a partial RAW line or JPEG frame. Two complete service windows and two timer ticks must fit in the remaining block time. Crossing the bound or losing DMA register ownership cannot publish an ambiguous bank. Hardware validation still requires an identified source, measured PIXCLK/blanking and a trace comparing actual DMA words with the observed bus.
