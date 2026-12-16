/**
 * \file            platform_model.c
 * \brief           Bind injected test owners to the production C coordinator.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-07
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "platform_model.h"
#include "platform_lifecycle_impl.h"

nx_platform_start_result_t
nx_model_platform_start(const nx_platform_lifecycle_plan_t* plan,
                        nx_platform_lifecycle_state_t* state,
                        nx_platform_diagnostic_t* diagnostic) {
    return nx_platform_enter_local(plan, state, diagnostic, plan, false);
}

nx_result_t nx_model_platform_stop(const nx_platform_lifecycle_plan_t* plan,
                                   nx_platform_lifecycle_state_t* state,
                                   nx_platform_diagnostic_t* diagnostic) {
    return nx_platform_leave_local(plan, state, diagnostic, plan,
                                   NX_PLATFORM_STOPPING);
}

nx_result_t nx_model_platform_suspend(const nx_platform_lifecycle_plan_t* plan,
                                      nx_platform_lifecycle_state_t* state,
                                      nx_platform_diagnostic_t* diagnostic) {
    return nx_platform_leave_local(plan, state, diagnostic, plan,
                                   NX_PLATFORM_SUSPENDING);
}

nx_platform_start_result_t
nx_model_platform_resume(const nx_platform_lifecycle_plan_t* plan,
                         nx_platform_lifecycle_state_t* state,
                         nx_platform_diagnostic_t* diagnostic) {
    return nx_platform_enter_local(plan, state, diagnostic, plan, true);
}
