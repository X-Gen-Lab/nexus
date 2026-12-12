/**
 * \file            platform_lifecycle.h
 * \brief           Static platform coordination and call-scoped diagnostics.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-07
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_CORE_PLATFORM_LIFECYCLE_H
#define NEXUS_CORE_PLATFORM_LIFECYCLE_H

#include "nexus/core/lifecycle.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief           Independent startup and cleanup results, retained effects.
 * \note            remaining_effects describes still-owned platform effects,
 *                  including an already-live platform after a refused restart;
 *                  it is not a count of effects newly acquired by this call.
 *                  Dedicated system nonzero effect masks remain intact. The
 *                  coordinator uses bit zero as a generic responsibility flag.
 */
typedef struct {
    nx_result_t primary;
    nx_result_t cleanup;
    uint32_t remaining_effects;
} nx_platform_start_result_t;

/** \brief Cold lifecycle stage; errors remain in the normal result. */
typedef enum {
    NX_PLATFORM_PHASE_NONE,
    NX_PLATFORM_PHASE_CONTEXT,
    NX_PLATFORM_PHASE_SYSTEM,
    NX_PLATFORM_PHASE_RESOURCES,
    NX_PLATFORM_PHASE_CONTROLLER
} nx_platform_phase_t;

/**
 * \brief           Caller-owned metadata, accessed only during this call.
 * \note            Controller indices are resolved controller positions, not
 *                  typed factory IDs. SIZE_MAX means no controller. Success
 *                  clears every field. Cleanup never replaces primary facts.
 */
typedef struct {
    nx_platform_phase_t phase;
    size_t controller_index;
    nx_platform_phase_t cleanup_phase;
    size_t cleanup_controller_index;
} nx_platform_diagnostic_t;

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
    NX_PLATFORM_STARTING,
    NX_PLATFORM_RUNNING,
    NX_PLATFORM_STOPPING,
    NX_PLATFORM_SUSPENDING,
    NX_PLATFORM_SUSPENDED,
    NX_PLATFORM_RESUMING
} nx_platform_lifecycle_stage_t;

/**
 * \brief           Zero-initialized storage for one serialized platform.
 * \note            Fields are read-only to callers. bound identifies the plan
 *                  responsible for System cleanup. initialized counts the
 *                  remaining physical-controller prefix, including a failed
 *                  step that still owns effects. Only RUNNING admits new
 *                  work. STOPPING only permits stop, SUSPENDING only suspend.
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

/**
 * \brief           Start the selected system, resources and physical owners.
 * \param[in]       plan: Immutable typed dispatch and resolved ordinals.
 * \param[in,out]   state: Caller-owned zero or completely released storage.
 * \param[out]      diagnostic: Optional call-scoped metadata; never retained.
 * \return          Primary result, independent cleanup result and effects.
 * \note            Caller-serialized cold context only. Context is checked
 *                  before effects and again before immediate rollback. Failed
 *                  initialization withdraws the retained prefix in reverse
 *                  order, stopping at the first refusal. Start of a live
 *                  platform returns STATE; synchronous reentry returns BUSY
 *                  without changing the supplied diagnostic output.
 *                  An unresolved System cleanup binds the plan even with a
 *                  missing effect mask. Conflicting success and cleanup error
 *                  from System return STATE and retain the cleanup error.
 *                  No allocation, discovery, scheduler or I/O forwarding.
 */
nx_platform_start_result_t
nx_platform_lifecycle_start(const nx_platform_lifecycle_plan_t* plan,
                            nx_platform_lifecycle_state_t* state,
                            nx_platform_diagnostic_t* diagnostic);

/**
 * \brief           Retry remaining controllers, shared resources and system.
 * \param[in]       plan: Exact live plan, or the original idle platform plan.
 * \param[in,out]   state: Same storage and retained concrete owner receipts.
 * \param[out]      diagnostic: Optional call-scoped output; never retained.
 * \return          SUCCESS only after all dedicated owners prove withdrawal.
 * \note            Join direct writers, IRQ consumers and borrowers first.
 *                  A refused context leaves the previous stage unchanged.
 *                  After admission, any failure during withdrawal retains
 *                  the remaining prefix and system; already released later
 *                  controllers are not repeated. Service BUSY owners before
 *                  retrying. Even an idle stop checks context
 *                  and permanent resource guards. Synchronous reentry returns
 *                  BUSY without writing diagnostic. Caller serialization and
 *                  each owner's context/deadline contracts remain mandatory.
 */
nx_result_t nx_platform_lifecycle_stop(const nx_platform_lifecycle_plan_t* plan,
                                       nx_platform_lifecycle_state_t* state,
                                       nx_platform_diagnostic_t* diagnostic);

/**
 * \brief Drain controllers and shared resources while retaining System.
 * \param[in] plan: Same immutable plan that established the live platform.
 * \param[in,out] state: Exact retained owner, serialized by the caller.
 * \param[out] diagnostic: Optional call-scoped phase/ordinal, never retained.
 * \return SUCCESS only after complete drain; BUSY/IO keeps the remaining
 *         prefix and System. Resume is refused until suspension completes.
 * \note Joins every application borrower first. Optional suspend hooks keep
 *       independent autonomous domains; absent hooks use ordinary release.
 *       This does not enter sleep, alter time, feed watchdogs or cancel loans.
 *       A suspended plan remains bound and cannot be replaced or fully stopped
 *       until resume reestablishes the retained owners. Repeating suspend
 *       checks context without releasing twice. Reentry returns BUSY.
 */
nx_result_t
nx_platform_lifecycle_suspend(const nx_platform_lifecycle_plan_t* plan,
                              nx_platform_lifecycle_state_t* state,
                              nx_platform_diagnostic_t* diagnostic);

/**
 * \brief Rebuild the same static cold controllers after System restoration.
 * \param[in] plan: Same immutable static connections, with System already live.
 * \param[in,out] state: Successfully suspended owner, not a partially drained
 *                       or ordinary stopped platform.
 * \param[out] diagnostic: Optional call-scoped primary/cleanup metadata.
 * \return Primary/cleanup result; System remains retained even after a clean
 *         resume rollback. Failed drain requires a suspend retry. Repeated
 *         resume after success returns STATE.
 * \note Does not invoke system_start, start a scheduler or replay requests.
 *       The SoC power owner establishes the replacement time epoch first.
 *       Each concrete cold/resume owner performs its real hardware admission;
 *       resources_resume reacquires shared pins/resources before controllers.
 *       Missing optional hooks use ordinary acquire/resources_acquire. Product
 *       code explicitly bridges/replaces deadlines and resubmits work.
 */
nx_platform_start_result_t
nx_platform_lifecycle_resume(const nx_platform_lifecycle_plan_t* plan,
                             nx_platform_lifecycle_state_t* state,
                             nx_platform_diagnostic_t* diagnostic);

#ifdef __cplusplus
}
#endif
#endif
