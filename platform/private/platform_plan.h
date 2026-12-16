/**
 * \file            platform_plan.h
 * \brief           Static connections and serialized platform state.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-07
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_PLATFORM_PLAN_H
#define NEXUS_PLATFORM_PLAN_H

#include "nexus/core/lifecycle.h"
#include "nexus/platform/lifecycle.h"

/**
 * \brief           Fixed platform connections, without per-controller state.
 * \note            Callbacks dispatch exact typed owners; no runtime lookup,
 *                  register interpreter or generic action stream is involved.
 *                  Every admission finishes before system_start. A successful
 *                  system_start establishes the system boundary; a failed one
 *                  reports its own cleanup and retained effects. Resources may
 *                  retain effects after failed acquisition and always receive
 *                  release before the system. resources_release also checks
 *                  permanent pre-C owners, even when no controller started.
 *                  system_release receives true for a bound System, including
 *                  a failed startup with unresolved cleanup. It receives
 *                  false only for an idle stop. resources_resume (or its
 *                  resources_acquire fallback) must confirm a live System
 *                  before rebuilding owners, even on an empty platform.
 *                  Controller acquire reports failed-step responsibility;
 *                  release succeeds only after the concrete receipt is clear.
 *                  Permanent SRAM, RTC and watchdog policy remains in those
 *                  dedicated C owners. permanent_effects marks pre-C effects
 *                  on every failed start, including context rejection.
 *                  At most UINT16_MAX physical controllers are permitted;
 *                  larger plans reject before any owner callback.
 */
typedef struct {
    size_t controller_count;
    const size_t* ordinals;
    nx_result_t (*context_check)(void);
    nx_result_t (*admit)(size_t index);
    nx_platform_start_result_t (*system_start)(void);
    nx_result_t (*resources_acquire)(void);
    nx_result_t (*resources_release)(void);
    nx_result_t (*system_release)(bool owned);
    nx_lifecycle_acquisition_t (*acquire)(size_t index);
    nx_result_t (*release)(size_t index);
    bool permanent_effects;
    nx_result_t (*suspend)(size_t index);
    nx_lifecycle_acquisition_t (*resume)(size_t index);
    nx_result_t (*resources_resume)(void);
} nx_platform_lifecycle_plan_t;

/** \brief A retained System or full prefix alone never implies readiness. */
typedef enum {
    NX_PLATFORM_OFF = 0,
    NX_PLATFORM_RUNNING,
    NX_PLATFORM_STOPPING,
    NX_PLATFORM_SUSPENDING,
    NX_PLATFORM_SUSPENDED
} nx_platform_lifecycle_stage_t;

/**
 * \brief           Zero-initialized storage for one serialized platform.
 * \note            Fields are read-only to callers. bound identifies the plan
 *                  responsible for System cleanup. initialized counts the
 *                  remaining physical-controller prefix, including a failed
 *                  step that still owns effects. Only RUNNING admits new
 *                  work. STOPPING only permits stop, SUSPENDING only suspend.
 *                  During acquisition stage keeps its last committed value.
 *                  operating rejects synchronous reentry and is not a lock.
 *                  Plan, static connections and owner storage remain alive and
 *                  unchanged until complete withdrawal. Separate platforms must
 *                  own disjoint hardware and mutable owner storage.
 */
typedef struct {
    const void* bound;
    uint16_t initialized;
    bool operating;
    nx_platform_lifecycle_stage_t stage;
} nx_platform_lifecycle_state_t;

/**
 * \brief           Check lifecycle admission for new application work.
 * \param[in]       state: Serialized storage for this platform.
 * \return          True only after a complete start or resume, outside calls.
 * \note            Serialize the check and admission with lifecycle changes.
 *                  Hardware health and per-port checks remain with the owners.
 *                  Continue servicing outstanding loans during withdrawal.
 */
static inline bool
nx_platform_lifecycle_ready(const nx_platform_lifecycle_state_t* state) {
    return state != NULL && !state->operating && state->bound != NULL &&
           state->stage == NX_PLATFORM_RUNNING;
}

#endif
