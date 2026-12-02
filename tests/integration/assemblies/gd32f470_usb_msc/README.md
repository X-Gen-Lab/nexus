# GD32F470ZGT6 USBFS read-only mass storage reference

The exact software fixture uses the existing 25 MHz crystal, 240 MHz HCLK,
48 MHz USB clock and PA11/PA12 AF10 internal PHY plan. PA9 is isolated. EP0
uses 64-byte control packets. EP1 supplies exactly two 64-byte bulk directions,
with no interrupt endpoint. The board power arrangement and the approved USB
device identity remain product decisions. The built-in VID/PID is for software
testing. The reference renders the chip UID as a hexadecimal string
descriptor. A product must provide a unique serial within its identity scheme.

`Nexus::USBMSC` implements a single read-only Bulk-Only Transport LUN. Its
caller owns EP0, activation, STM32/GD32 provider selection and the active
`nx_block_port_t` session. This consumer exposes four RAM blocks containing
test bytes. The blocks contain no filesystem. It supports INQUIRY, REQUEST
SENSE, TEST UNIT READY, MODE SENSE(6), READ CAPACITY(10) and READ(10).
WRITE(10) returns DATA PROTECT and performs no media write. The finite
transfer uses one 512-byte buffer even when reading multiple blocks.

A malformed CBW causes both directions to halt. Bulk-Only Reset joins any
accepted packet borrow without changing data toggles. The host then clears
both endpoint halts. The block caller retains the sector buffer until the
USB request has settled. Full-speed PIO, software register models and
ARM/source-SDK builds are the selected boundaries. Physical USB enumeration,
electrical timings, host interoperability, write access, high speed and
filesystem mounting are unassessed.

[USB-IF Bulk-Only Transport Rev1.0](https://www.usb.org/sites/default/files/usbmassbulk_10.pdf) · [GD32F4xx User Manual Rev3.5, USBFS](https://www.gd32mcu.com/data/documents/userManual/GD32F4xx_User_Manual_Rev3.5.pdf)
