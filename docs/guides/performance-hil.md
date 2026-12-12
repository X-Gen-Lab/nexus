---
id: docs-guides-performance-hil
type: how-to
audience: maintainer
source_language: en
---

(docs-guides-performance-hil)=
# Measure resources and prepare hardware acceptance

Use this guide to separate linked software costs from physical MCU behavior.
The platform supplies measurement and HIL tooling; products choose workloads,
electrical limits, safe outputs and release policy. No Board is physically qualified
until real equipment executes its reviewed scope.

Retrieve the [fixed source](source-checkout.md), then prepare selected dependencies and
the locked toolchain for the exact selected assembly.

## Measure an exact image

Record clean source, assembly/resolved digest, dependencies, compiler and flags.
Build the same workload before and after a change. Check actual ELF/BIN/map and
resource reports, not estimates derived from object counts. Separate Flash LOAD,
Flash footprint, each physical RAM reservation, MSP, task stack/TCB, queue and I/O
buffers. Stack capacity is not a measured stack high-water value.

The [build contract](../reference/contracts/build-system.md) owns resource checks.
Use maintained `tools/measurement/` gates; [execution budgets](../reference/contracts/platform/execution-budgets.md)
state scope. A speed claim needs units, clock, input size, load, sampling method
and uncertainty. DWT 32-bit snapshots require a bounded wrap interval; host arrival
timestamps do not establish MCU cycles or IRQ latency.

For current F4 DMA, verify selected SRAM reachability and exclude CCM. DMA
completion, peripheral wire completion and borrow settlement remain separate.
No cache contract is inferred from a retired chip reference.

For a maintained whole-component example, use the
[F407 network reference](../../tests/integration/assemblies/f407_qiming_network/README.md).
It links the real selected MAC rings and RX payloads, DP83848, copied-RX lwIP
TCP, TLS and MQTT under one baremetal assembly. Its resource report includes the
8 KiB MSP reservation; there are no RTOS task stacks or libc heap in that exact
assembly. Read the ELF total before using the documented symbol groups to locate
costs. A 64 KiB TLS arena or an lwIP pool count alone is not a subsystem budget.

This reference deliberately lacks trusted UTC and does not establish an
authenticated MCU session. Linked costs, host protocol execution, actual
allocator/stack high-water and physical network operation remain separate
observations. Keep the current profile when it meets the product budget; only
introduce a narrower profile after measuring a real constraint and verifying its
preserved behavior.

## Compare costs without changing the question

Resource regression compares equivalent CPU, ABI, optimization, clock, backend,
routes, modes, stack/heap budgets and compiler identity. Use explicit nonnegative
growth limits for each metric. A comparison that adds a controller, slot or mode
explains marginal cost; it does not prove an equivalent implementation became
smaller. Keep actual ELF files and load-layout reports with the comparison.

Flash LOAD, RAM intervals, provider state, buffers and reserved RTOS storage are
separate views; nested categories must not be summed twice. Product stack usage
cannot be inferred from an arbitrary symbol name. Dynamic high-water marks require
measurement. Shared operation tables need a retained-symbol audit in actual ELF
variants before changing their organization; no measured benefit means no
production table split justified by this experiment.

Physical IRQ latency and throughput require raw acquisition, explicit units,
image/station identity, clock and load. A host test duration is not MCU cycles;
the largest observed latency is not WCET. Unexecuted measurements remain
`not_executed`, without guessed thresholds or converted model results.

## Prepare without operating equipment

First configure and build the selected maintained assembly. For the Qiming
baremetal reference, these repository-root commands consume its actual output:

```sh
python tools/dev/dev.py prepare --scope preset --preset stm32-qiming-baremetal --allow-network
python tools/dev/dev.py configure --preset stm32-qiming-baremetal
python tools/dev/dev.py build --preset stm32-qiming-baremetal --parallel 4
python tools/hil/prepare.py     --fixture tools/hil/fixtures/stm32f407_qiming_v31.json     --resolved build/stm32-qiming-baremetal/generated/resolved.json     --report /tmp/nexus-hil-preparation.json
python tools/hil/measure.py plan     --fixture tools/hil/fixtures/stm32f407_qiming_v31.json     --resolved build/stm32-qiming-baremetal/generated/resolved.json     --report /tmp/nexus-hil-measurement-plan.json
```

The locked ARM compiler must be on `PATH`. Check the part, pins, selected modes
and `not_executed` cases in reports. Preparation does not open serial, flash or
power equipment. Numeric limits and instruments remain unbound until reviewed.
A new physical fixture requires separately reviewed wiring, station admission
and tooling. Retired chip-specific protocols do not enter the current F4 plan.

ThreadX preparation uses [independent acquisition contracts](../../tools/hil/threadx.md)
for tasks, IRQ wake, context, stack, deadlines, lifecycle and fail-stop. Select
one of the three maintained M4 Boards for a physical plan; Native establishes
host software behavior only. Generate the OS plan from the exact resolved
ThreadX configuration with `tools/hil/os_acceptance.py plan`. These seven cases
do not inherit FreeRTOS low-power acceptance contracts. Their plans remain
`prepared_unbound` / `not_executed` until real equipment supplies the required
observations and the full station admission succeeds.

## Execute only a real reviewed station

Bind the observed PCB revision, part, UID, probe, wiring and supply to the exact
ELF, resolved configuration and resource report. Pin acquisition tools, recipe,
instruments and numeric limits. The [image profiles](../../tools/hil/README.md)
require an independent inspection record. Identify, flash, verify and reset,
then capture GPIO and serial in that order when selected. Only UART images
require a stable serial path. Always record cleanup. Failed cleanup retains
station quarantine pending physical inspection. Software reference fixtures
remain ineligible for station admission.

Capture completion means executed but unqualified. Validate the actual smoke,
measurement and OS records separately. Do not synthesize physical traces or
convert a software model into HIL. Qualification covers recorded observations;
it does not establish unobserved WCET, electrical safety or a product release.

## Compare two admitted raw measurements

After actual acquisition, compare two existing raw records and their station
admissions. Run from the same fixed source root; use a new report path you own:

```sh
python tools/hil/measure.py compare \
    --baseline-raw /path/baseline-raw.json \
    --baseline-admission /path/baseline-admission.json \
    --candidate-raw /path/candidate-raw.json \
    --candidate-admission /path/candidate-admission.json \
    --report /path/new-comparison.json
```

Both admissions and raw traces are revalidated, including their permitted age
(`--maximum-age-s` defaults to 86400). Comparison requires matching hardware,
station, fixture, effective configuration profile, workload bytes, clock, load,
executor, IRQ policy, measurement method, calibration, resolution, observation
window and metric sample counts. Source and ELF identities may differ for an
implementation comparison; acquisition-specific DWT epochs may also differ.
Source provenance is retained separately from effective configuration equality.
Changing the workload or mode answers a different question and rejects here.

The report retains original metrics and signed minimum, maximum and mean deltas.
Success is `status = compared` with `physical_status = comparison_only`: it
compares previously acquired observations and never operates equipment. It does
not label a direction as better, establish statistical significance, infer WCET
or promote a candidate. Synthetic regression traces only test the comparison
contract. Without actual raw acquisitions, physical measurements remain
`not_executed`; no baseline values or thresholds are fabricated.
