/**
 * \file            gd32f470_stop.h
 * \brief           Liangshan KEY_UP Deep-sleep with a fresh IRC16M time domain
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F470_STOP_H
#define NX_GD32F470_STOP_H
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
} nx_gd32f470_stop_result_t;

/**
 * \brief Retire the drained platform, wait for PA0 rising and start IRC16M
 * anew. \note For the dedicated KEY_UP baremetal assembly with no selected
 * peripheral borrowers. The caller owns the closed barrier, excludes foreign
 * register and NMI clock writers, and retires every old absolute deadline.
 * before_us and after_us belong to different time domains whenever time_retired
 * is true. Waiting requires an actual wake source. WFI may return spuriously.
 */
nx_gd32f470_stop_result_t nx_gd32f470_stop_enter(nx_clock_barrier_t barrier);

/** \brief Retry retained wake-source cleanup and restart under the same
 * barrier. */
nx_gd32f470_stop_result_t nx_gd32f470_stop_recover(nx_clock_barrier_t barrier);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F470_STOP_H */
