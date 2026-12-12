/**
 * \file window.h
 * \brief GD32 APB1 window watchdog ownership through hardware reset
 * \author Nexus Team
 */
#ifndef NX_GD32_WINDOW_WATCHDOG_H
#define NX_GD32_WINDOW_WATCHDOG_H
#include "nexus/io/watchdog.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint16_t configuration;
    uint8_t ticks, reload, effects, priority;
    bool saved_debug;
    volatile bool warning;
} nx_gd_window_t;
extern const nx_watchdog_ops_t nx_gd_window_ops;
nx_result_t nx_gd_window_admit(const nx_gd_window_t* owner, uint32_t ticks);
nx_result_t nx_gd_window_prepare(nx_gd_window_t* owner, uint32_t ticks);
nx_result_t nx_gd_window_prepare_warning(nx_gd_window_t* owner, uint32_t ticks,
                                         uint32_t priority);
nx_result_t nx_gd_window_close(nx_gd_window_t* owner);
#ifdef __cplusplus
}
#endif
#endif
