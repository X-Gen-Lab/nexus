# GD32F470 pure SDIO function software consumer

The exact `GD32F470ZGT6` profile owns PC8/D0, PC12/CK and PD2/CMD at AF12,
IRC48M/CK48M and the same SDIO controller. The board is a software wiring
reference; external stable 3.3 V power, pull-ups, a pure I/O card and removal
observation belong to the product. Physical execution is `not_executed`.

Select `assembly.toml` for CMD52-only control, `read.toml` for finite CMD53
reads, or `write.toml` for finite CMD53 writes. All use one-bit PIO at nominal
200 kHz with clock power saving disabled. Activation is explicit. Combo cards,
MMC, four/eight-bit data, IRQ and DMA are refused by these profiles.

CMD53 admits one power-of-two unit of complete words: 4..512 bytes for reads
or 4..32 bytes for writes. The block mode requires an explicit matching FBR
size. Byte-mode and block-mode power-of-two constraints are independently
reported by `nx_sdio_io_limits`; this matters because the STM32F4 PIO byte
profile can admit non-power-of-two lengths. The RM specifies 32-bit FIFO access
and rounded word counts but does not define the final byte lanes; no 1/2/3-byte
tail is invented. Source SDK consumers rebuild against the same exact headers;
there is no binary ABI promise.

A submission only borrows the request and its full declared buffer. Caller
service advances at most eight receive words per call; the entire <=8-word
transmit block is queued under a restored IRQ mask. No worker or dynamic
storage exists. Read count, fresh CRC/end, FIFO/run state and card readiness
are separate checks. Cancellation/timeout/error retains the borrow until the
host and card references are withdrawn. A write cannot be truncated merely
because TXRUN is zero or DAT0 is high. Observed active host gate/reset loss
permanently quarantines the borrow; an unobserved foreign reset is outside the
mandatory exclusive hardware ownership contract.

Partial activation never assumes that an RCA or missing CMD7 response proves
selection. Only the manual's preselection CCCR.RES path repairs that state;
a refused reset retains the owner. A known selected session disables I/O
functions and interrupts before deselection. Repeating CMD7 is not used as a
state proof.

Run configuration boundaries from a complete development checkout:

```sh
PYTHONDONTWRITEBYTECODE=1 python -B -m unittest discover \
    -s tests/integration/assemblies/gd32f470_sdio_functions -p test_package.py -v
```

Normal CMake consumes this fixture with `find_package(Nexus CONFIG REQUIRED)`,
`NEXUS_ASSEMBLY_FILE` and the maintained ARM toolchain. Native models prove
software decisions; an ARM ELF proves compilation/linkage/resources. Neither
proves a real socket, card interoperability, throughput, electrical timing or
full platform qualification.
