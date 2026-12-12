/**
 * \file            platform_lifecycle_impl.h
 * \brief           Compile-visible platform coordination for fixed C calls.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-08
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_CORE_PLATFORM_LIFECYCLE_IMPL_H
#define NEXUS_CORE_PLATFORM_LIFECYCLE_IMPL_H

#include "nexus/core/platform_lifecycle.h"

/* Expose fixed connections and optional diagnostics to the caller's optimizer.
 * The checked generic API uses this same body with runtime arguments. Fixed
 * bindings supply a unique, stable token as identity; generic calls use plan.
 * A token keeps live-plan rejection without retaining a folded callback table.
 */
#if defined(__GNUC__) || defined(__clang__)
#define NX_PLATFORM_ENTRY static inline __attribute__((always_inline))
#else
#define NX_PLATFORM_ENTRY static inline
#endif

/** \brief Validate every connection before any external callback. */
static inline bool
nx_platform_plan_valid_local(const nx_platform_lifecycle_plan_t* plan) {
    return plan != NULL && plan->context_check != NULL && plan->admit != NULL &&
           plan->system_start != NULL && plan->resources_acquire != NULL &&
           plan->resources_release != NULL && plan->system_release != NULL &&
           plan->acquire != NULL && plan->release != NULL &&
           plan->controller_count <= UINT16_MAX &&
           (plan->controller_count == 0U || plan->ordinals != NULL);
}

/** \brief Summarize responsibility retained before or during this call. */
static inline uint32_t
nx_platform_retained_effects_local(const nx_platform_lifecycle_plan_t* plan,
                                   const nx_platform_lifecycle_state_t* state) {
    return plan->permanent_effects || (state != NULL && state->bound != NULL)
               ? 1U
               : 0U;
}

/** \brief An empty controller prefix may still own a live or failed System. */
static inline bool
nx_platform_off_local(const nx_platform_lifecycle_state_t* state) {
    return state->stage == NX_PLATFORM_OFF && state->bound == NULL &&
           state->initialized == 0U;
}

/** \brief Reset only the supplied call-scoped observation. */
static inline void
nx_platform_diagnostic_reset_local(nx_platform_diagnostic_t* diagnostic) {
    if (diagnostic != NULL) {
        *diagnostic = (nx_platform_diagnostic_t){
            NX_PLATFORM_PHASE_NONE, SIZE_MAX, NX_PLATFORM_PHASE_NONE, SIZE_MAX};
    }
}

/** \brief Keep primary and cleanup stage observations independent. */
static inline void
nx_platform_diagnostic_phase_local(nx_platform_diagnostic_t* diagnostic,
                                   bool cleanup, nx_platform_phase_t phase,
                                   size_t ordinal) {
    if (diagnostic == NULL) {
        return;
    }
    if (cleanup) {
        diagnostic->cleanup_phase = phase;
        diagnostic->cleanup_controller_index = ordinal;
    } else {
        diagnostic->phase = phase;
        diagnostic->controller_index = ordinal;
    }
}

/** \brief Only the matching operation may retry an incomplete withdrawal. */
static inline bool
nx_platform_can_drain_local(const nx_platform_lifecycle_plan_t* plan,
                            const nx_platform_lifecycle_state_t* state,
                            const void* identity,
                            nx_platform_lifecycle_stage_t target) {
    if (state->stage == NX_PLATFORM_OFF) {
        return target == NX_PLATFORM_STOPPING && nx_platform_off_local(state);
    }
    if (state->bound != identity ||
        state->initialized > plan->controller_count) {
        return false;
    }
    switch (state->stage) {
        case NX_PLATFORM_RUNNING:
            return state->initialized == plan->controller_count;
        case NX_PLATFORM_STOPPING:
        case NX_PLATFORM_SUSPENDING:
            return state->stage == target;
        case NX_PLATFORM_SUSPENDED:
            return target == NX_PLATFORM_SUSPENDING && state->initialized == 0U;
        default:
            return false;
    }
}

/** \brief Withdraw the exact prefix, then resources and optionally System.
 * \note Rollback starts from a failed acquisition. Its retry obligation must
 *       survive even a refused cleanup context. An explicit context refusal
 *       precedes all withdrawal effects and leaves the old stage intact.
 */
NX_PLATFORM_ENTRY nx_result_t nx_platform_drain_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    nx_platform_lifecycle_stage_t target, bool cleanup) {
    const bool suspend = target == NX_PLATFORM_SUSPENDING;
    if (cleanup) {
        state->stage = target;
    }
    nx_platform_diagnostic_phase_local(diagnostic, cleanup,
                                       NX_PLATFORM_PHASE_CONTEXT, SIZE_MAX);
    nx_result_t result = plan->context_check();
    if (result != NX_SUCCESS) {
        return result;
    }
    if (state->stage == NX_PLATFORM_SUSPENDED) {
        return NX_SUCCESS;
    }
    if (state->bound != NULL) {
        state->stage = target;
    }
    while (state->initialized != 0U) {
        const size_t index = state->initialized - 1U;
        nx_platform_diagnostic_phase_local(diagnostic, cleanup,
                                           NX_PLATFORM_PHASE_CONTROLLER,
                                           plan->ordinals[index]);
        result = suspend && plan->suspend != NULL ? plan->suspend(index)
                                                  : plan->release(index);
        if (result != NX_SUCCESS) {
            return result;
        }
        --state->initialized;
    }
    nx_platform_diagnostic_phase_local(diagnostic, cleanup,
                                       NX_PLATFORM_PHASE_RESOURCES, SIZE_MAX);
    result = plan->resources_release();
    if (result != NX_SUCCESS) {
        return result;
    }
    if (suspend) {
        state->stage = NX_PLATFORM_SUSPENDED;
    } else {
        nx_platform_diagnostic_phase_local(diagnostic, cleanup,
                                           NX_PLATFORM_PHASE_SYSTEM, SIZE_MAX);
        result = plan->system_release(state->bound != NULL);
        if (result != NX_SUCCESS) {
            return result;
        }
        state->bound = NULL;
        state->stage = NX_PLATFORM_OFF;
    }
    nx_platform_diagnostic_phase_local(diagnostic, cleanup,
                                       NX_PLATFORM_PHASE_NONE, SIZE_MAX);
    return NX_SUCCESS;
}

/** \brief All cold admission precedes System acquisition and owner writes. */
NX_PLATFORM_ENTRY nx_platform_start_result_t nx_platform_start_system_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity) {
    nx_platform_start_result_t result = {NX_SUCCESS, NX_SUCCESS, 0U};
    if (!nx_platform_off_local(state)) {
        result.primary = NX_ERROR_STATE;
        return result;
    }
    for (size_t index = 0U; index < plan->controller_count; ++index) {
        nx_platform_diagnostic_phase_local(diagnostic, false,
                                           NX_PLATFORM_PHASE_CONTROLLER,
                                           plan->ordinals[index]);
        result.primary = plan->admit(index);
        if (result.primary != NX_SUCCESS) {
            return result;
        }
    }
    state->stage = NX_PLATFORM_STARTING;
    nx_platform_diagnostic_phase_local(diagnostic, false,
                                       NX_PLATFORM_PHASE_SYSTEM, SIZE_MAX);
    result = plan->system_start();
    if (result.cleanup != NX_SUCCESS) {
        nx_platform_diagnostic_phase_local(diagnostic, true,
                                           NX_PLATFORM_PHASE_SYSTEM, SIZE_MAX);
        if (result.primary == NX_SUCCESS) {
            result.primary = NX_ERROR_STATE;
        }
    }
    if (result.primary == NX_SUCCESS) {
        state->bound = identity;
    } else if (result.remaining_effects != 0U || result.cleanup != NX_SUCCESS) {
        state->bound = identity;
        state->stage = NX_PLATFORM_STOPPING;
    } else {
        state->stage = NX_PLATFORM_OFF;
    }
    return result;
}

/** \brief Commit RUNNING only after all resources and controllers succeed. */
NX_PLATFORM_ENTRY nx_platform_start_result_t nx_platform_build_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity, bool resume) {
    nx_platform_start_result_t result = {NX_SUCCESS, NX_SUCCESS, 0U};
    if (resume &&
        (state->bound != identity || state->stage != NX_PLATFORM_SUSPENDED ||
         state->initialized != 0U)) {
        result.primary = NX_ERROR_STATE;
        return result;
    }
    nx_platform_diagnostic_phase_local(diagnostic, false,
                                       NX_PLATFORM_PHASE_CONTEXT, SIZE_MAX);
    result.primary = plan->context_check();
    if (result.primary != NX_SUCCESS) {
        return result;
    }
    if (resume) {
        state->stage = NX_PLATFORM_RESUMING;
    } else {
        result =
            nx_platform_start_system_local(plan, state, diagnostic, identity);
        if (result.primary != NX_SUCCESS) {
            return result;
        }
    }
    nx_platform_diagnostic_phase_local(diagnostic, false,
                                       NX_PLATFORM_PHASE_RESOURCES, SIZE_MAX);
    result.primary = resume && plan->resources_resume != NULL
                         ? plan->resources_resume()
                         : plan->resources_acquire();
    for (size_t index = 0U;
         result.primary == NX_SUCCESS && index < plan->controller_count;
         ++index) {
        nx_platform_diagnostic_phase_local(diagnostic, false,
                                           NX_PLATFORM_PHASE_CONTROLLER,
                                           plan->ordinals[index]);
        const nx_lifecycle_acquisition_t acquired =
            resume && plan->resume != NULL ? plan->resume(index)
                                           : plan->acquire(index);
        result.primary = acquired.result;
        if (acquired.result == NX_SUCCESS || acquired.retained) {
            ++state->initialized;
        }
    }
    if (result.primary == NX_SUCCESS) {
        state->stage = NX_PLATFORM_RUNNING;
    } else {
        result.cleanup = nx_platform_drain_local(
            plan, state, diagnostic,
            resume ? NX_PLATFORM_SUSPENDING : NX_PLATFORM_STOPPING, true);
        result.remaining_effects =
            nx_platform_retained_effects_local(plan, state);
    }
    return result;
}

/** \brief Serialize acquisition callbacks and report retained responsibility.
 */
NX_PLATFORM_ENTRY nx_platform_start_result_t nx_platform_enter_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity, bool resume) {
    nx_platform_start_result_t result = {NX_ERROR_INVALID, NX_SUCCESS, 0U};
    const bool valid = nx_platform_plan_valid_local(plan) && identity != NULL;
    if (state != NULL && state->operating) {
        result.primary = NX_ERROR_BUSY;
        result.remaining_effects =
            valid ? nx_platform_retained_effects_local(plan, state) : 0U;
        return result;
    }
    nx_platform_diagnostic_reset_local(diagnostic);
    if (!valid) {
        return result;
    }
    if (state == NULL) {
        result.remaining_effects =
            nx_platform_retained_effects_local(plan, NULL);
        return result;
    }
    state->operating = true;
    result = nx_platform_build_local(plan, state, diagnostic, identity, resume);
    state->operating = false;
    if (result.primary == NX_SUCCESS) {
        nx_platform_diagnostic_reset_local(diagnostic);
    } else {
        if (result.remaining_effects == 0U) {
            result.remaining_effects =
                nx_platform_retained_effects_local(plan, state);
        }
        if (plan->permanent_effects) {
            result.remaining_effects |= 1U;
        }
    }
    return result;
}

/** \brief Check withdrawal admission before any owner callback. */
NX_PLATFORM_ENTRY nx_result_t nx_platform_leave_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity, nx_platform_lifecycle_stage_t target) {
    if (state != NULL && state->operating) {
        return NX_ERROR_BUSY;
    }
    nx_platform_diagnostic_reset_local(diagnostic);
    if (state == NULL || identity == NULL ||
        !nx_platform_plan_valid_local(plan)) {
        return NX_ERROR_INVALID;
    }
    if (!nx_platform_can_drain_local(plan, state, identity, target)) {
        return NX_ERROR_STATE;
    }
    state->operating = true;
    const nx_result_t result =
        nx_platform_drain_local(plan, state, diagnostic, target, false);
    state->operating = false;
    if (result == NX_SUCCESS) {
        nx_platform_diagnostic_reset_local(diagnostic);
    }
    return result;
}

NX_PLATFORM_ENTRY nx_platform_start_result_t nx_platform_lifecycle_start_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity) {
    return nx_platform_enter_local(plan, state, diagnostic, identity, false);
}

NX_PLATFORM_ENTRY nx_result_t nx_platform_lifecycle_stop_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity) {
    return nx_platform_leave_local(plan, state, diagnostic, identity,
                                   NX_PLATFORM_STOPPING);
}

NX_PLATFORM_ENTRY nx_result_t nx_platform_lifecycle_suspend_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity) {
    return nx_platform_leave_local(plan, state, diagnostic, identity,
                                   NX_PLATFORM_SUSPENDING);
}

NX_PLATFORM_ENTRY nx_platform_start_result_t nx_platform_lifecycle_resume_local(
    const nx_platform_lifecycle_plan_t* plan,
    nx_platform_lifecycle_state_t* state, nx_platform_diagnostic_t* diagnostic,
    const void* identity) {
    return nx_platform_enter_local(plan, state, diagnostic, identity, true);
}

#undef NX_PLATFORM_ENTRY

#endif
