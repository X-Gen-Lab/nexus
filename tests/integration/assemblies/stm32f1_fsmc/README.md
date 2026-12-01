# STM3210E-EVAL SRAM and CN16 reference

The MB672-F103ZGT6-D06 board connects U1, an IS61WV51216BLL-10MLI
512K × 16 asynchronous SRAM, to FSMC NE3. A 1 MiB CPU data window begins at
`0x68000000`. The board routes PE0/PE1 to BLE/BHE for byte and halfword
accesses. The assembly claims the 40 SRAM pads and holds the three sibling
device selects high at PD7, PG9 and PG12 while it owns the shared bus.

The approved HSI8 System supplies a nominal 8 MHz HCLK. FSMC Mode 1 uses
one read/write timing, expressed as RM0008 §21.5.4 register fields.
The fixture programs ADDSET=1, ADDHLD=1, DATAST=3 and BUSTURN=1. The
address phase is two HCLK cycles. The second phase is four cycles for
writes and six for reads.
These settings give ample margin over the specified 10 ns SRAM speed
grade. The exact voltage and physical timing remain to be measured.

Use the typed `work_sram` factory reference, acquire a zeroed
`nx_memory_window_lease_t`, and use direct CPU loads and stores within its
extent. Join all pointer users before releasing the original lease and its
epoch. A live lease prevents bank withdrawal. Stop restores the owned bank,
pads and clock in order. Failed cleanup retains ownership for a retry.

The fixture runs acquisition, geometry and release. A debugger-controlled
probe is compiled for byte and halfword access. It defaults to disabled.
This profile is for data in an exclusive CPU lease. Startup memory, DMA,
executable memory, allocation, NOR, NAND and display modes require their
own admission.

[ST UM0488 Rev7](https://www.st.com/resource/en/user_manual/um0488-evaluation-board-with-stm32f103zx-mcu-stmicroelectronics.pdf)
· [MB672 D06 schematic, sheets 6 and 8](https://www.st.com/resource/en/schematic_pack/mb672-f103zgt6-d06_schematic.pdf)
· [ISSI SRAM datasheet](https://www.issi.com/WW/pdf/61-64WV51216.pdf)

## CN16 8080-16

`zg-lcd.toml` selects CN16 on STM3210E-EVAL MB672 D06 with the
`cn16_wiring = "fsmc-8080"` declaration. Sheet 8 shows PG12/NE4 through
R77 to CS, PD5/NWE through R80 to WR, PD4/NOE to RD, and PF0/A0 to RS.
UM0488 section 5.17 also identifies bank 4. Its Table 14 CS row lists
bank 3, which the D06 schematic assigns to SRAM. Check PCB population,
including R77/R80 and the optional serial straps, before hardware use.

The selected 16-bit CPU command and data addresses are `0x6C000000`
and `0x6C000002`. The same FSMC owner configures the selected bank with
HSI8 and one conservative read/write timing. Other board chip selects
stay high until withdrawal. The synchronous `nx_parallel16_endpoint_t`
uses finite deadlines and returns settled word counts. The fixture
leaves panel initialization, protocol and timing measurement to the
actual module integration.

## NAND512W3A2DN6E raw read

`zg-nand-read.toml` selects the D06 U3 population and JP7 in its 1–2
position. PD6 observes the R/B signal as a GPIO input. FSMC hardware WAIT
is disabled. NCE2 uses PD7. A16 and A17 select command and address cycles
at `0x70010000` and `0x70020000`.

Read ID returns the two-byte signature `20 76`. The authored part and JP7
conditions require confirmation on the actual board. Each raw page has
512 B of data and 16 B of spare area. The reference reads one page and its
spare bytes through the typed NAND face. It leaves bit-error correction,
bad blocks and flash translation to a separate consumer. Program, erase
and ECC output requests are outside the selected mode.

Verify U3 marking, JP7, VDD, R/B edge timing and the measured bus cycles
before hardware use. [MB672 D06 sheet 6](https://www.st.com/resource/en/schematic_pack/mb672-f103zgt6-d06_schematic.pdf)
· [Numonyx Rev7 sections 6.2, 6.8 and Table 21](https://datasheet.octopart.com/NAND512W3A2DZA6E-Numonyx-datasheet-180659020.pdf)
