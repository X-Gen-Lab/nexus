# GD32F470ZGT6 RMII software reference

The LQFP144 example uses PA1 for REF_CLK, PA7 for CRS_DV, PC4/PC5 for RXD0/RXD1 and PG11/PG13/PG14 for TX_EN/TXD0/TXD1. PC1 drives MDC and PA2 carries bidirectional MDIO with an external pull-up. Each pad selects AF11.

The example assumes a 3.3 V MCU and PHY, 25 MHz MCU crystal, and a separate 50 MHz ±50 ppm CMOS oscillator feeding PA1 and DP83848CVV X1. Strap the PHY for RMII at address 1 with auto-negotiation. Observe TI reset, power-up and strap timing, including the 84 ms minimum RMII power-up stabilization. The PHY and reference must remain clocked through DMA reset and withdrawal. PCB wiring, timing, wire traffic and physical stop have not been measured.

The externally owned PHY is admitted by its Clause 22 ID. The example advertises full-duplex 10/100, reads the latch-low BMSR twice and applies the link state observed from PHYSTS. MAC management uses HCLK/102 at 240 MHz. The station waits for a unicast experimental EtherType 0x88B5 frame addressed to 02:0c:34:00:00:02 with payload byte 1. It returns one frame to the sender with payload byte 2, using bounded submit, service and withdrawal. Descriptor rings and RX buffers reside in the 192 KiB main SRAM. A failed or busy stop retains the borrowed buffers and the peripheral clock for retry.

The raw MAC admits its configured station address and broadcast traffic through the default destination address filter. Software reports receiver completions/discards and unavailable events. The GD32F47x/F42x Rev1.7 errata §2.14.1–4 restrict this example to RMII, software checksums and single-frame DMA operation. An extended transmit interframe gap is possible on all three listed revisions. The raw assemblies provide ordinary four-word descriptors. The raw data path has no measured wire timing.


Select `counters.toml` to read the six hardware MSC counters through
`nx_factory_eth_counters_ref(NX_ETH_REF_LAN)`. The counter session starts
after a hardware reset acknowledgement. Counts saturate at 0xffffffff.
The six sequential reads preserve their values and acknowledge the respective
threshold indications. No interrupt is requested for those indications.
The MAC session must be running. Reads during stop or after clock loss fail.
The raw port's software receive/discard counts remain available independently.

Select `timestamp.toml` for one eight-word descriptor ring per direction on the
same external RMII interface. The public frame port accepts one in-band 0x8100
C-tag and scatter/gather buffers. Each retained receive loan keeps its DMA
descriptors and all four MAC clock gates until it is returned. At a 240 MHz
HCLK, fine update uses a 20 ns subsecond increment and addend 894784853.
A new local epoch starts after initialization. Hardware capture validity on
the final descriptor distinguishes wire events from reads of the running
counter. The example receives a local test frame, requests a timestamp on
one reply and checks that both captures belong to the same clock epoch.
No external clock synchronization, timestamp uncertainty or physical
latency has been measured.

### Magic Packet receiver

`wake.toml` selects the terminal MAC wake detector after the DP83848C has
negotiated a live link. Send a Magic Packet containing the selected station
address 02:0c:34:00:00:02. The example expects one detector event within five
seconds. The MCU keeps its 240 MHz run clock throughout the wait.

Arming requires empty TX loans and no held RX frame, retires the normal DMA
rings, keeps the ordinary MAC wake interrupt masked and uses EXTI19 as a rising
event. The wake function owns no NVIC vector. The receiver and external
50 MHz reference stay active. Only the hardware MPKR flag records a received
Magic Packet. An unrelated pending EXTI line or elapsed deadline cannot
establish packet reception.

After reception or timeout, stop and restart the platform before sending
ordinary frames. If the RX clock is slow to acknowledge the read-clear flag,
repeat the wait or platform stop while keeping the PHY and its external
clock active. Cancelling an armed detector can require a completed MAC core
reset because software cannot clear PWD by writing zero. Retained clock and
event-line ownership permit the caller to retry cleanup. Whole-MCU
Deep-sleep, physical network wake and remote pattern filters have no
qualification record for this wiring.

The standard gap uses IGBS[19:17] = 0 (RM Rev3.5 §27.4.1, pp875–876).
The peripheral library names this selection 96BIT. Both normal and enhanced
drivers check the configured selection before accepting a link. The transmitter
can extend the wire interval under erratum 2.14.3. The frame-level host model
exercises a matching station or broadcast destination, a foreign destination,
a truncated Magic Packet and a damaged copy of its station address.
