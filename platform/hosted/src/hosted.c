/**
 * \file            hosted.c
 * \brief           Serialize cold transactions without masking callbacks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/platform/hosted.h"
#include "nexus/arch/atomic.h"

/** \brief A failed claim never reads a concurrent transaction's state. */
static nx_result_t claim(nx_hosted_t* host) {
    if (host == NULL || (uintptr_t)host % _Alignof(nx_hosted_t) != 0 ||
        sizeof(*host) > UINTPTR_MAX - (uintptr_t)host) {
        return NX_ERROR_INVALID;
    }
    uint32_t expected = 0;
    return nx_atomic_u32_compare_exchange_acq_rel(&host->busy, &expected, 1)
               ? NX_SUCCESS
               : NX_ERROR_BUSY;
}

/** \brief Only serialize this engine. All callbacks run outside IRQ guards. */
static nx_result_t transition(nx_hosted_t* host,
                              const nx_lifecycle_plan_t* plan,
                              nx_lifecycle_operation_t operation) {
    nx_result_t result = claim(host);
    if (result != NX_SUCCESS) {
        return result;
    }
    result = operation == NX_LIFECYCLE_START
                 ? nx_lifecycle_start(plan, &host->state)
                 : nx_lifecycle_stop(plan, &host->state);
    nx_atomic_u32_store_release(&host->busy, 0);
    return result;
}

/** \brief The core engine preserves both acquisition and rollback results. */
nx_result_t nx_hosted_attach(nx_hosted_t* host,
                             const nx_lifecycle_plan_t* plan) {
    return transition(host, plan, NX_LIFECYCLE_START);
}

/** \brief Retry the unreleased prefix without stopping any host service. */
nx_result_t nx_hosted_detach(nx_hosted_t* host,
                             const nx_lifecycle_plan_t* plan) {
    return transition(host, plan, NX_LIFECYCLE_STOP);
}

/** \brief Reject overlapping output to preserve the ownership receipt. */
nx_result_t nx_hosted_snapshot(nx_hosted_t* host, nx_lifecycle_state_t* out) {
    uintptr_t start = (uintptr_t)out;
    uintptr_t base = (uintptr_t)host;
    if (out == NULL || start % _Alignof(nx_lifecycle_state_t) != 0 ||
        sizeof(*out) > UINTPTR_MAX - start ||
        sizeof(*host) > UINTPTR_MAX - base ||
        (start < base + sizeof(*host) && base < start + sizeof(*out))) {
        return NX_ERROR_INVALID;
    }
    nx_result_t result = claim(host);
    if (result == NX_SUCCESS) {
        *out = host->state;
        nx_atomic_u32_store_release(&host->busy, 0);
    }
    return result;
}
