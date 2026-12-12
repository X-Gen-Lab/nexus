/**
 * \file            debug_hold.h
 * \brief           Explicit debugger-halt policy for the GD32 timebase and RTC
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_SOC_GD32_DEBUG_HOLD_H
#define NEXUS_SOC_GD32_DEBUG_HOLD_H
#include "nexus/core/status.h"
#ifdef __cplusplus
extern "C" {
#endif
enum nx_gd32_debug_source {
    NX_GD32_DEBUG_TIMEBASE = 1U << 0,
    NX_GD32_DEBUG_RTC = 1U << 1
};
/**
 * \brief Hold selected counters while a debugger halts the core.
 * \param[in] sources: Nonzero combination of supported source bits.
 * \return SUCCESS after readback, BUSY when another session owns the policy,
 * UNSUPPORTED for RTC on F403, IO on register mismatch.
 * \note Use in a privileged serialized diagnostic thread. The timebase is
 * TIMER1. Holding it pauses logical deadlines while halted. A held F4xx RTC
 * also pauses calendar progression. Coordinate with the probe so that it
 * leaves the selected bits to firmware. Call end after IO to retry cleanup.
 * Each watchdog driver retains ownership of its own debug-freeze policy.
 */
nx_result_t nx_gd32_debug_hold_begin(uint32_t sources);
/**
 * \brief Restore the original values of the selected bits on this MCU.
 * \return SUCCESS when fully restored or idle; IO retains the receipt so the
 * caller can retry. Unrelated live control bits retain their current values.
 */
nx_result_t nx_gd32_debug_hold_end(void);
#ifdef __cplusplus
}
#endif
#endif
