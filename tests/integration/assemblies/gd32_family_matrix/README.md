# GD32 exact-part software matrix

`cases.json` records all 104 ordering codes in the seven reviewed datasheets.
Each row identifies its original ordering/feature tables and source digest.
The production authority remains the selected package's physical variants and
its locked vendor device catalogue. No Board wiring is inferred from a package.

Run the complete configuration and rejection contracts from the Nexus root:

```sh
.venv/bin/python -B tests/integration/assemblies/gd32_family_matrix/test_family_matrix.py -v
```

Build the public CMake graph in a new output directory for every exact part:

```sh
PATH="$PWD/.venv/bin:/absolute/reviewed-arm/bin:$PATH" \
PYTHONDONTWRITEBYTECODE=1 .venv/bin/python -B \
  tests/integration/assemblies/gd32_family_matrix/verify.py \
  --output /absolute/fresh/gd32-family-images
```

The 79 GD32F405/407/425/427/450/470 images retain the reviewed silicon PA4
GPIO face. The 25 GD32F403 images retain the platform only; the separately
maintained F403 EVAL GPIO reference has its own route and acceptance scope.
Every build uses one compiler job. Explicit `--part` arguments produce a
development subset and never establish the complete 104-part scope.
Both the observer and the configuration test accept `--package gd32f403` or
`--package gd32f4xx`; they then access only that package.
The observer uses the caller PATH and `--toolchain`/`CMAKE_TOOLCHAIN_FILE`
selection, and records the actual toolchain identity. It requires a full
developer checkout; it does not reconstruct missing evidence tools from an
installed SDK or silently fall back to the original checkout.
The CMake consumer and package-scoped configuration tests remain independent
inputs for normal installed SDK verification.

The observer checks the actual vendor startup compilation, selected macro,
vector extent, initial MSP, Reset entry, configuration digest, zero heap,
and the public firmware graph's ELF budget result. ELF, BIN, map, actual
commands, and raw stdout/stderr remain in the output. Total physical SRAM
includes optional TCM/ADDSRAM; neither is silently added to the default linker
domain. The RAM observations must therefore distinguish physical capacity
from the SRAM used by the minimal image.

Every named core and peripheral vector is checked against the exact device
catalogue and the linked Thumb symbol. Reserved slots must be zero and each
selected IRQ must have a strong handler.

Add `--fault` to select the existing Cortex-M4 fault component on any matrix
part. For example, `--part GD32F403ZET6 --part GD32F470ZGT6 --fault` builds
both families. The consumer supplies a 1 KiB emergency stack and a 160-byte
first-fault record in ordinary SRAM outside startup zeroing. The linker checks
the 2 KiB main stack bound. The observer verifies four strong fault owners,
the emergency stack pointer, and the NOLOAD record in each ELF. The default
image omits this storage and the exception dispatcher. Actual SRAM retention
depends on the reset source and board. Export or acknowledgement of a record
belongs to the external application.

The full run additionally links 80 KiB of BSS against the two equal-Flash
F403 CCT6/CCT7 parts, and 300 KiB of ROM against CCT6/CET6. The larger
memory must link; the smaller memory must fail at the real linker extent.
An arbitrary command failure cannot satisfy either negative control.

Flash code/data capacities do not imply equal fetch timing. F425/F427/F470
have the RM's explicit 4 KiB page-erase mode. F405/F407/F450 retain sector
geometry, including the documented DBS=0 condition for the 1 MiB layout.
This matrix selects no Flash programming/erase driver. F403 uses 2 KiB pages
through the first 512 KiB and 4 KiB pages in the remaining bank.

These are bounded software configuration/link observations. The report records
source observations and their stability separately; an uncommitted development
run is not a clean release candidate. No device execution, HIL, other peripheral
mode, timing, safety certification or product qualification is established.

### 断点期间的计数器行为

以 `-DNEXUS_GD32_MATRIX_DEBUG_HOLD=ON` 构建诊断程序时，程序通过可选目标
`Nexus::GD32DebugHold` 设置 TIMER1 的断点保持位，离开会话时恢复原值。
F4xx 还支持独立的 RTC 保持位。F403 对包含 RTC 的请求返回
`NX_ERROR_UNSUPPORTED`，整个请求在写寄存器前退出。F470 看门狗继续由其装配的
`debug_freeze` 配置控制。选择保持 TIMER1 会暂停断点期间的逻辑时间，
选择保持 RTC 会暂停日历。正常装配使用原来的时基和日历行为。

For optional internal RAM, add `[memory.regions.tcm]` or
`[memory.regions.addsram]` with an explicit `limit_bytes` to an assembly whose
exact part has the selected bank. The same consumer uses static initializers
and checks its zero-initialized sentinels in a constructor. Its NOINIT symbols
let a reset observer seed RAM before executing the real image and check
preservation at entry to main. Default assemblies omit these objects.
