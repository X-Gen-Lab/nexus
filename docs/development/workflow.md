---
id: docs-development-workflow
type: how-to
audience: maintainer
source_language: en
---

(docs-development-workflow)=
# Develop with TDD and normal commit gates

Use this workflow to develop a change, review its contract and qualify the
exact source tree before delivery.

## Install and check tools

First complete the [fixed source and recursive dependency guide](../guides/source-checkout.md).
From that repository root, install the maintenance tools:

```sh
python scripts/setup/install_dev_tools.py
.venv/bin/python -m pip install -r dependencies/environment-tools.txt
python tools/dev/dev.py doctor
```

Windows uses `.venv/Scripts/python.exe`. Installation establishes pre-commit and
commit-msg hooks. Hooks inspect staged inputs without staging or silently fixing
files. Preserve unstaged work and actual failure diagnostics; never bypass hooks.

## Prepare the pinned host test framework

GoogleTest and GoogleMock come from the pinned `ext/googletest` submodule. The source lock records the official upstream base and selected organization patch separately.
Source retrieval does not initialize the entire host-test graph. Prepare the
complete maintenance scope explicitly before running platform tests:

```sh
python tools/dev/dev.py prepare --scope native --allow-network
```

To initialize only this submodule, use
`git submodule update --init --recursive ext/googletest` instead. Preparation may
use the network; CMake configuration uses only the prepared local source and
fails if the required source is missing, differs from the pin or has local
modifications. It neither fetches a dependency nor substitutes a system
installation. The framework stays in the host test graph; ARM builds and firmware
SDK consumers do not require it.

## Execute RED, GREEN and review

For new C behavior or defect fixes, first add a meaningful GoogleTest/GoogleMock
regression. Execute it and retain the expected failure reason and original command.
Implement the smallest correct production change, execute GREEN, then refactor.
Mock external ports/MMIO, not the implementation being tested. Cover relevant
rejection, cancellation, drain, overflow, quarantine and instance isolation.
Python production tools use stdlib unittest with the same actual RED/GREEN rule.

```sh
python scripts/ci/tdd_gate.py --all --preset native-debug
```

The full gate builds the pinned offline framework and executes the complete CTest
catalogue, then verifies exact unfiltered GoogleTest identities and fresh XML.
The commit hook and Native CI share that execution plan. Empty, skipped, partial, stale or changed
inputs fail. The hook checks the staged tree remains unchanged; CI independently
executes the gate. The framework is host-only C++17; firmware remains C11.
Automation proves execution, while retained development logs document historical
RED/GREEN order. Pure prose or diagram edits need corresponding document checks
and semantic review rather than mirrored implementation tests.

The commit gate writes its selected hardware assemblies and expansion reasons to `build/native-debug/tdd/arm-selection.json` for the default preset. It builds the ordinary firmware target and records checked ELF identities in `execution.json`. A private C edit can reuse a verified compiler dependency record. Missing information expands the hardware check. The examples build entry and the Native gate reuse a warm Ninja tree with matching configuration inputs. Set `NEXUS_TOOL_JOBS` within `NEXUS_BUILD_JOBS` to run independent tool modules concurrently.

## Run local validation when Actions is unavailable

Use the same maintained entry points as CI. The complete TDD gate above runs
the complete Native CTest plan and the three regular tool domains, `testing`,
`configure` and `ci`; independent runtime validation uses
`native_contracts.py` after configuring and building each of `native-debug`,
`native-release`, `native-asan` and `native-tsan`. Full CI also executes the
separate `integration` and `freertos` scopes. Documentation tests, the
strict bilingual build and independent Source SDK consumers verify
their separate boundaries. See the [engineering handbook](../reference/contracts/engineering.md)
for scope and concurrency rules.

For cold sanitizer builds on low-core hosts, give the existing matrix an explicit
finite per-command budget, for example:

```sh
NEXUS_COMMAND_TIMEOUT=5400 python tools/dev/dev.py matrix --jobs 1 --parallel-modes 1
```

This invocation overrides the 1800-second default without changing test scope.

Record actual source commit, configuration, tool identities, commands, exit codes
and fresh reports in the pull request. A failed, partial or interrupted run keeps
its real result. Local execution does not establish a GitHub Actions status,
server branch rule, software release or physical HIL result.

## Assign work and review the result

One maintainer handles routine work in one session. Select responsibilities by
the contracts and risks a change touches. One contributor can cover several.
For a public interface, ownership, lifecycle, concurrency, IRQ/DMA, clock,
persistence or recovery change, agree on invariants and acceptance cases before
implementation and assign an independent reviewer.

| Responsibility | Work and evidence to hand over |
| --- | --- |
| Chief Architect | Define the contract, dependency boundaries and acceptance cases. Resolve conflicts across work packages. |
| Runtime Engineer | Check Core, I/O and OS lifecycle contracts, including borrow lifetime, deadlines, cancellation and shutdown. |
| Hardware Engineer | Check Arch primitives and identify the exact part, board, provider and mode. Trace clock, IRQ and DMA ordering and record any outstanding board tests. |
| Configuration Engineer | Trace assembly and hardware facts through validation, typed IR and generated output. Show rejection of conflicting resources. |
| Component Engineer | Verify the selected component through its public ports, including its failure paths and external product responsibilities. |
| Toolchain Engineer | Verify configuration, build and link on the selected toolchain and exercise the relocated SDK with an independent consumer when affected. |
| QA Engineer | Derive regressions from the contract. Retain the original RED and GREEN results and check relevant fault paths. |
| Security Auditor | Review affected trust boundaries, input validation, dependency provenance and credential handling. Trace each finding to its fix or open risk. |
| Performance Engineer | Compare Flash, RAM, execution or build cost under the same inputs. Identify the image and workload for measured values. |
| Documentation Engineer | Check the affected contract, examples, diagrams and translation against the implementation. Run the strict bilingual build. |
| Release Engineer | Match the delivery claims to the exact source, dependency pins, artifacts and applicable qualification results. Record outstanding physical checks. |
| Independent Auditor | Compare the integrated diff and raw evidence with the agreed contract. Report blocking findings and recheck corrections. |

Give each parallel task a fixed baseline, disjoint files and a separate build
directory. Keep total jobs within the available CPU, RAM and disk budgets.
When QA and implementation are separate, QA hands over the executed RED first,
with the tested source and binary identities. For each handoff, record the
contract, base and resulting diff, commands, exit codes and links to original
logs or artifacts. Name the owner of each open issue and any missing evidence.

The Independent Auditor works in a separate context, receives the contract,
diff and original evidence, and stays out of implementation discussions and
edits. When only self-review is available, record it as such and keep required
independent review pending. Return failed checks and findings to the owner.
The owner fixes the cause and reruns affected checks. The reviewer verifies the
revised diff and results. The lead maintainer owns final acceptance, freezes the
integrated tree with pinned dependencies, runs the applicable gates below and
accepts only the scope supported by that tree's evidence.

## Keep feedback fast and evidence complete

For substantial changes, apply the [risk and acceptance rules](../reference/contracts/engineering.md).
Before editing, agree on a representative task and its success criteria.
Have someone outside the implementation start at the README and repeat an
equivalent task on each revision. Record the outcome, hints, files touched,
active time and tool wait separately. Label AI-assisted trials and leave human
acceptance pending until an independent person has performed the task.

Use a focused development run for the behavior being changed, then execute the
normal complete acceptance gates for the final source. Discover the maintained
case names instead of adding duplicate test programs. Retain the original RED
failure, GREEN result and actual command. A filter or a cached result cannot
qualify a complete candidate.

`python tools/dev/dev.py timings /path/to/receipts` summarizes existing process
receipts without rerunning work. Separate preparation, configuration, compilation,
tests, documentation and SDK consumption. Preserve failed/cancelled attempts and
unknown CPU or RSS observations; overlapping wall times are not additive elapsed
time. Compare equivalent source/tool/profile scopes before attributing a speedup.

On Linux, a normally reaped process, including a nonzero exit, can have
`resource_usage` observed by `wait4`: user/system CPU seconds and
`maximum_process_rss_bytes`.
The scope is the waited process and descendants it has already reaped. The RSS
value is the largest observed single-process peak, not simultaneous process-tree
memory. Timeout, cancellation, launch failure, older receipts and other platforms
retain unknown values rather than estimating them from wall time.

The timings summary exposes `measured_resource_attempts` and
`maximum_observed_process_rss_bytes` while preserving each original receipt.
Aggregate `cpu_seconds`, `peak_rss_bytes` and `cache_hits` remain unknown because
nested receipts can double-count work and these observations do not establish a
global memory peak or cache behavior. Compare cold and warm attempts separately
under the same toolchain, source and profile; measurements from a small tool
regression do not quantify whole-project build improvement.

Choose an explicit finite compiler budget for available RAM and disk, not just
CPU count. Reuse verified source/tool preparation and ordinary incremental builds;
invalidate changed configuration, dependencies and generated inputs normally.
Do not cache acceptance reports, restore incompatible objects or parallelize two
mutations of the same build tree. Full gate discovery, actual exits, output
identities and failure/cancellation retention remain mandatory.

The commit gate configures and builds once for unchanged staged inputs, then runs
the complete Native CTest plan, verifies exact GoogleTest identities and runs
complete affected tool modules. Known firmware
implementation changes need no auxiliary domain. Headers and declarative facts
select configuration contracts and the single global support check. Changed test
modules run in full; known tool implementations use maintained module mappings.
Unknown paths or missing known coverage retain full domains. Commit reports state
`commit-tools` and `qualification=false`; they do not claim full-domain acceptance
or filter cases inside selected modules.

Before merge or delivery, independently execute the complete tool domains,
relevant ARM links and Source SDK consumers. `--all` and `--tools all` always run
the three regular domains. `dev.py check` runs the same gate after a repository-wide
style check. Complete CI
also runs all four Native modes, without repeating tool tests per mode or the
full Native execution in the tool job. A quick commit does not replace these
results, and successful qualification reports are never cached.

`doctor` only diagnoses the selected environment and tool versions. Ordinary
configure/build commands keep process logs and actual exits; add `--record-provenance`
explicitly when preparing an identified image for device operations. The testing
domain checks the global capability matrix and derived documentation once.
Local peripheral tests use their own inputs instead of scanning every assembly.

Before deleting a test, identify its behavioral obligation and independent
remaining coverage. Remove only an obsolete behavior or a demonstrated duplicate
of the same contract. Keep tests that expose rejected ownership, retained borrows,
instance isolation, cancellation, IRQ ordering, real vendor behavior or external
SDK consumption. A passing implementation-shaped assertion alone is not an
independent substitute. If the audit finds no safe deletion, retain the test;
shrinking a count is not an optimization objective.

## Preserve style and scope

Use the unchanged `.clang-format` and `.editorconfig`: 80 columns, four spaces,
attached braces, type-attached pointer stars and backslash Doxygen comments.
Public headers document context, deadline, ownership and failures. Source comments
explain invariants and hardware ordering instead of repeating declaration parameters.
New/changed files pass whole-file checks; existing frozen debt may only shrink.

Commit one reviewable change with Conventional Commits. Review interface/configuration
changes together with diagrams, examples, translation and execution scope. Keep
products, workers, private PCB and recovery policy outside Nexus. Record actual
source/configuration/tool/ELF identities and physical pending items; a successful
commit or CI does not promote a product release.

For a GitHub or API merge commit, retain the default title
`Merge pull request #N from owner/branch`. A custom merge title must use the
existing Conventional Commit format, for example `chore: merge PR #N`.
Squash commit titles follow the same Conventional Commit format. Preserve the
existing commit-message checks.
