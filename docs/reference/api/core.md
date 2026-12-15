---
id: reference.api.core
type: reference
audience: consumer
source_language: en
---

# Core: requests, status and time

These declarations come from public header files. Selection, lifecycle,
supported execution modes and physical authorization remain bounded by the
corresponding design and support records.

## Lifecycle ownership

Use [Core resource transactions](../../../core/include/nexus/core/lifecycle.h) for reversible resources. Supply zero-initialized state, keep the plan and owner receipts alive, and retry retained reverse cleanup with `nx_lifecycle_stop`.

For an assembled platform use `nx_platform_start()` and `nx_platform_stop()` from `nexus_bindings.h`. Platform owns the plan for System, shared resources and physical controllers. Check the [result and diagnostic types](../../../platform/include/nexus/platform/lifecycle.h) for primary errors, cleanup errors and retained effects. Serialize lifecycle calls and join users before stop. Factory lookup and ordinary I/O stay independent of this sequence.

Keep `primary` and `cleanup` separately. After a failed cold start, keep admission closed. If rollback fails or effects remain, the lifecycle owner keeps the contexts alive and retries `nx_platform_stop()` after addressing the fault. A failed stop may already have withdrawn some ports. Continue required drain service and retry stop without repeating application I/O. A failed resume with incomplete rollback requires a suspend retry because System remains live.

`remaining_effects` can include permanent resources or a previously running platform. A refused restart gives the caller no right to stop that platform. With a fresh zeroed diagnostic, `nx_platform_start_diagnosed()` reports `NX_PLATFORM_PHASE_CONTEXT` for a context refusal or a restart rejected before acquisition. Synchronous reentry preserves the diagnostic. The [robot consumer](../../../tests/integration/robot/node.c) separates admission, final indicator access and withdrawal so a retry never writes a released GPIO.

(fault_8h)=

## fault.h

```{doxygenfile} fault.h
:project: nexus
```

(memory_8h)=

## memory.h

```{doxygenfile} memory.h
:project: nexus
```

(request_8h)=

## request.h

```{doxygenfile} request.h
:project: nexus
```

(request__observer_8h)=

## request_observer.h

```{doxygenfile} request_observer.h
:project: nexus
```

(stack__observation_8h)=

## stack_observation.h

```{doxygenfile} stack_observation.h
:project: nexus
```

(status_8h)=

## status.h

```{doxygenfile} status.h
:project: nexus
```

(time_8h)=

## time.h

```{doxygenfile} time.h
:project: nexus
```


## silicon.h

```{doxygenfile} core/include/nexus/core/silicon.h
:project: nexus
```

## lifecycle.h

```{doxygenfile} core/include/nexus/core/lifecycle.h
:project: nexus
```

## Platform results and diagnostics

```{doxygenfile} platform/include/nexus/platform/lifecycle.h
:project: nexus
```
