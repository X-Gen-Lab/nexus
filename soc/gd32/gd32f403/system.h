/**
 * \file            system.h
 * \brief           GD32F403 cold clock and monotonic timer lifecycle
 * \author          Nexus Team
 */
#ifndef NX_GD403_SYSTEM_H
#define NX_GD403_SYSTEM_H
#include "nexus/core/platform_lifecycle.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Admit the selected clock and TIMER1 from cold task context. */
nx_platform_start_result_t nx_gd403_system_start(void);
/** \brief Withdraw the time domain and restore the owned clock effects. */
nx_result_t nx_gd403_system_release(bool started);
/** \brief Validate that the selected time domain is currently running. */
bool nx_gd403_system_ready(void);
/** \brief Query the handoff receipt for the selected USART clock and pads. */
bool nx_gd403_uart_resources_held(void);
/** \brief Acquire the selected route after the timebase starts. */
nx_result_t nx_gd403_resources_acquire(void);
/** \brief Restore the selected route after the USART publisher stops. */
nx_result_t nx_gd403_resources_release(void);
/** \brief Commit TIMER1 wraps acknowledged by the masked SRAM Flash pulse. */
void nx_gd403_flash_account_wraps(uint32_t count);
/** \brief Withdraw a lost TIMER1 epoch once the masked FMC pulse is idle. */
void nx_gd403_flash_time_lost(void);
/** \brief Account one latched TIMER1 overflow before the next 65536 us wrap. */
void TIMER1_IRQHandler(void);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD403_SYSTEM_H */
