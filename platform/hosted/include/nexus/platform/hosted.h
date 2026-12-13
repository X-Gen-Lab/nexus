/**
 * \file            hosted.h
 * \brief           Serialized attachment to a running vendor environment
 * \author          Nexus Team
 */
#ifndef NEXUS_PLATFORM_HOSTED_H
#define NEXUS_PLATFORM_HOSTED_H
#include "nexus/core/lifecycle.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \brief Zero-initialized, caller-owned, atomic-capable internal storage.
 * \note Fields are private while live. Use one owner per disjoint plan.
 */
typedef struct {
    uint32_t busy;
    nx_lifecycle_state_t state;
} nx_hosted_t;
/**
 * \brief           Attach a static plan under exclusive task ownership.
 * \param[in,out]   host: Live static attachment, initially zero.
 * \param[in]       plan: Immutable plan with a running-task context check.
 * \return          Primary start result, BUSY for overlapping operations.
 * \note            Keep plan and resources until idle. Do not acquire the
 *                  host scheduler, clock or SDK singleton in this plan.
 */
nx_result_t nx_hosted_attach(nx_hosted_t* host,
                             const nx_lifecycle_plan_t* plan);
/**
 * \brief           Detach the remaining owned prefix in reverse order.
 * \param[in,out]   host: Same attachment with all consumers quiesced.
 * \param[in]       plan: Exact live plan.
 * \return          Cleanup result. Retry on the same storage after failure.
 */
nx_result_t nx_hosted_detach(nx_hosted_t* host,
                             const nx_lifecycle_plan_t* plan);
/**
 * \brief           Observe phase, remaining cursor and both error results.
 * \param[in,out]   host: Live attachment.
 * \param[out]      out: Separate storage. A bound identity is not a lease.
 * \return          SUCCESS, BUSY during transition or INVALID for bad input.
 */
nx_result_t nx_hosted_snapshot(nx_hosted_t* host, nx_lifecycle_state_t* out);
#ifdef __cplusplus
}
#endif
#endif
