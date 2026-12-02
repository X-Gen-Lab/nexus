/**
 * \file            watchdog.h
 * \brief           Private GD32F470 free-watchdog activation receipt
 * \author          Nexus Team
 */
#ifndef NX_GD470_WATCHDOG_H
#define NX_GD470_WATCHDOG_H
#include "nexus/io/watchdog.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_watchdog_state_t state;
    uint32_t saved_debug;
    bool initialized;
    bool lsi_owned;
    bool debug_owned;
    bool preparation_retained;
    uint32_t timer_count;
    uint32_t timer_period;
    uint32_t timer_capture;
    bool capture_armed;
    bool capture_owned;
    bool capture_started;
} nx_gd32_watchdog_state_t;
extern const nx_watchdog_ops_t nx_gd32_watchdog_ops;
/** \brief Bind the sole controller in privileged task context. */
nx_result_t nx_gd32_watchdog_initialize(nx_gd32_watchdog_state_t* port);
/** \brief Start the counter; later failures preserve its irreversible effect.
 */
nx_result_t nx_gd32_watchdog_enable(void* context, uint32_t timeout_us,
                                    bool debug_freeze,
                                    nx_watchdog_state_t* state);
/** \brief Reload after at least seven IRC32K intervals have elapsed. */
nx_result_t nx_gd32_watchdog_feed(void* context);
/** \brief Report the observed enable effect and any unknown timeout bounds. */
nx_result_t nx_gd32_watchdog_state(const void* context,
                                   nx_watchdog_state_t* state);
/** \brief Release reversible preparation or retain the irreversible owner. */
nx_result_t nx_gd32_watchdog_stop(nx_gd32_watchdog_state_t* port);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD470_WATCHDOG_H */
