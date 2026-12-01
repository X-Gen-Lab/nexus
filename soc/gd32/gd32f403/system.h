/**
 * \file            system.h
 * \brief           GD32F403 reset-clock and monotonic timer lifecycle
 * \author          Nexus Team
 */
#ifndef NX_GD403_SYSTEM_H
#define NX_GD403_SYSTEM_H
#include "nexus/core/platform_lifecycle.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Claim the reset IRC8M and the quiescent TIMER1 in task context. */
nx_platform_start_result_t nx_gd403_system_start(void);
/** \brief Withdraw the time domain and release only the owned timer. */
nx_result_t nx_gd403_system_release(bool started);
/** \brief Validate that the selected time domain is currently running. */
bool nx_gd403_system_ready(void);
/** \brief No shared peripheral gates are required by this reset-only profile.
 */
nx_result_t nx_gd403_resources(void);
/** \brief Account one latched TIMER1 overflow before the next 65536 us wrap. */
void TIMER1_IRQHandler(void);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD403_SYSTEM_H */
