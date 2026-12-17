# Vendor source versions

Gitlinks and imported GigaDevice source locks are the machine authorities.
This page records their reviewed identities; it does not replace dependency
verification or establish successful software or physical qualification.

## Shared Arm CMSIS-Core

| Identity | Recorded value |
| --- | --- |
| Repository | [ARM-software/CMSIS_6](https://github.com/ARM-software/CMSIS_6) |
| Official release tag | `v6.4.0`, published 2026-10-08; GitHub release `prerelease=false` |
| Locked commit | `af1b110e46a1720349f6f125e386e126767699bd` |
| Core(M) header version | `cmsis_version.h`: main `6`, sub `4` |
| Pack metadata at this commit | `ARM.CMSIS.pdsc` first release field: `6.4.0-rc` |
| Core license | Apache-2.0, with the original `LICENSE` and header notices |

The official release identity and the pack's literal metadata are separate
observations. Neither field is rewritten to make it agree with the other.
The seven maintained SoC family entries select this shared Core source; they
retain their own Device/startup and HAL/LL dependencies. GD32F470 previously
selected the vendor-bundled header whose version macros report 3.20 (its file
header separately says V3.30). That byte-locked import and its notices remain
unchanged. See [vendor boundaries](README.md) for build and Source SDK scope.

## STMicroelectronics dependencies

The root [`.gitmodules`](../.gitmodules) lists the approved fetch URLs.
The [platform support matrix](../docs/reference/platforms/support.md) defines
which devices and boards the platform supports. G4, H5, H7 and U5 are inventory.

| Nexus family | CMSIS Device gitlink | HAL/LL gitlink |
| --- | --- | --- |
| STM32F103 | `cmsis_device_f1`: `c8e9a4a4f16b6d2cb2a2083cbe5161025280fb22` | `stm32f1_hal`: `fee494a92b5ad331f92ad21f76c66a5cb83773ee` |
| STM32F407 | `cmsis_device_f4`: `8c79dcf2f1d866d139a5d66240083ae6194b6dd1` | `stm32f4_hal`: `6ef30cf0ef6cc29ad518f37b9e6de89b6b815f90` |
| STM32G474 | `cmsis_device_g4`: `25664ddc3a7624ae9627ae8c4c672073dc5b2539` | `stm32g4_hal`: `f5929f431f9effe45fbe18f5337e4753ced9ac92` |
| STM32H563 | `cmsis_device_h5`: `884b8dc78e41cbfca008363342b17f4a9e8641f7` | `stm32h5_hal`: `56e28dbebd720e3df2866dfaf438b525e9e8af04` |
| STM32H743 | `cmsis_device_h7`: `277b283ad9ab79ea85ee42920e371b019d7defb0` | `stm32h7_hal`: `65e5c7e40456f4d76d79f972738a16cb3a17762c` |
| STM32U575 | `cmsis_device_u5`: `624374fa1e21ca195d6f2102ac0caaa50d0ea4c8` | `stm32u5_hal`: `2552682ee5a0d6f826a6435750fc9267be65868b` |

The [STM32H747 device lock](../dependencies/stm32h747.lock.json) selects its
own files from the same H7 Device commit as the STM32H743.

## GigaDevice imports

GD32F303 uses the reviewed GD32F30x 3.0.3 selection; GD32F470 uses the GD32F4xx
3.3.3 `Firmware` subtree. Their per-file archive/content identities and license
notices remain in the respective `source.lock.json` and `LICENSES` files.
Changing the effective Core include source does not modify these imported files.

## Initialize and update

In a clean checkout, prepare only the dependencies selected by the build
preset. To check the Qiming bare-metal sources offline, run the following
command from the repository root.

```sh
python tools/dev/dev.py prepare --scope preset --preset stm32-qiming-baremetal
```

If sources are missing and network access is permitted, repeat the command with
`--allow-network`. For a mismatched checkout, preserve local edits and follow
the [dependency maintenance guide](../docs/development/dependencies.md).

An intentional upgrade reviews the upstream release and exact commit, licenses,
Device/Core compatibility, selected build graph and Source SDK closure. Change
the gitlink and its maintained dependency identities together, then execute the
applicable real compiler, device-contract and relocated-consumer gates. Do not
replace a reviewed pin with an upstream branch's latest commit or edit vendor
files to repair Nexus integration. Firmware configuration does not download
dependencies.

Execution records and their source identities remain separate from this inventory.
