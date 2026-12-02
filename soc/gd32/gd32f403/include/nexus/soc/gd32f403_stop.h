/**
 * \file            gd32f403_stop.h
 * \brief           GD32403Z-EVAL K2 Deep-sleep with a fresh IRC8M time domain
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F403_STOP_H
#define NX_GD32F403_STOP_H
#include "nexus/components/clock_domain.h"
#include "nexus/core/time.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    nx_result_t primary;
    nx_result_t cleanup;
    nx_time_us_t before_us;
    nx_time_us_t after_us;
    bool time_retired;
    bool wait_issued;
    bool wake_pending;
    bool run_restored;
    bool recovery_required;
    bool irq_mask_retained;
} nx_gd32f403_stop_result_t;

/**
 * \brief           Retire, wait for PA0 falling and start IRC8M anew.
 * \param[in]       barrier: Closed, drained epoch owned by the caller.
 * \return          Separate transition and recovery results for this epoch.
 * \note            Dedicated K2 bare-metal assembly. Begin from a fresh reset
 *                  with no software watchdog previously started. Exclude
 *                  foreign register writers and NMI clock changes.
 *                  The first stop attempt retires old deadlines, including
 *                  incomplete stop. If run_restored, after_us belongs to a
 *                  fresh epoch. WFI can return spuriously; wake_pending
 *                  represents a latched EXTI0 edge.
 */
nx_gd32f403_stop_result_t nx_gd32f403_stop_enter(nx_clock_barrier_t barrier);

/** \brief Retry retained wake-source cleanup and restart under the same
 * barrier. */
nx_gd32f403_stop_result_t nx_gd32f403_stop_recover(nx_clock_barrier_t barrier);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F403_STOP_H */
