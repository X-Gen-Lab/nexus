/**
 * \file            platform_model.h
 * \brief           Exercise the static C coordinator with injected owners.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-07
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_PLATFORM_MODEL_H
#define NEXUS_PLATFORM_MODEL_H

#include "platform_plan.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Invoke startup with the test plan as its stable identity. */
nx_platform_start_result_t
nx_model_platform_start(const nx_platform_lifecycle_plan_t* plan,
                        nx_platform_lifecycle_state_t* state,
                        nx_platform_diagnostic_t* diagnostic);

/** \brief Retry withdrawal of the remaining controller prefix and System. */
nx_result_t nx_model_platform_stop(const nx_platform_lifecycle_plan_t* plan,
                                   nx_platform_lifecycle_state_t* state,
                                   nx_platform_diagnostic_t* diagnostic);

/** \brief Suspend controllers while retaining System. */
nx_result_t nx_model_platform_suspend(const nx_platform_lifecycle_plan_t* plan,
                                      nx_platform_lifecycle_state_t* state,
                                      nx_platform_diagnostic_t* diagnostic);

/** \brief Resume the original plan without another System start. */
nx_platform_start_result_t
nx_model_platform_resume(const nx_platform_lifecycle_plan_t* plan,
                         nx_platform_lifecycle_state_t* state,
                         nx_platform_diagnostic_t* diagnostic);

#ifdef __cplusplus
}
#endif

#endif
