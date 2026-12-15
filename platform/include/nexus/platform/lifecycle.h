/**
 * \file            lifecycle.h
 * \brief           Platform startup results and call-scoped diagnostics.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-07
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_PLATFORM_LIFECYCLE_H
#define NEXUS_PLATFORM_LIFECYCLE_H

#include "nexus/core/status.h"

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
 *                  typed factory IDs. On success both phases are
 *                  NX_PLATFORM_PHASE_NONE and both controller indices are
 *                  SIZE_MAX (no controller). Cleanup never replaces primary
 *                  facts.
 */
typedef struct {
    nx_platform_phase_t phase;
    size_t controller_index;
    nx_platform_phase_t cleanup_phase;
    size_t cleanup_controller_index;
} nx_platform_diagnostic_t;

#endif
