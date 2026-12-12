# GD32F403 firmware source import

This directory contains the unmodified `Firmware` subtree of the GD32F403
Firmware Library V3.0.4, published on 2026-11-11 as GigaDevice document 132.
The downloaded archive contains the firmware archive and a vendor checksum.
The nested archive matches that checksum. The source lock records the SHA-256
of both archives and the size, digest and license of each imported file.
[Official catalog](https://www.gd32mcu.com/en/download?kw=GD32F403)

The version history in `Firmware/CMSIS/GD/GD32F403/Include/gd32f403.h` names
V3.0.4 (2026-08-10). Its standard peripheral library version macros encode
V3.0.3 (`0x03000300`). Archive identity is determined by
[`source.lock.json`](source.lock.json).

The 134 firmware files retain their original notices. The individual grants
cover 120 BSD-3-Clause files and 14 Apache-2.0 files. The notices and original
package agreement are available in [LICENSES](LICENSES/). Sections 5 and 6
of the agreement address portions supplied under open-source and third-party
terms. The import excludes the vendor's AddOn, IDE projects and examples.

Verify the installed firmware bytes from the repository root with
`python3 scripts/ci/verify_vendor_source.py --root vendors/gigadevice/gd32f403`.
