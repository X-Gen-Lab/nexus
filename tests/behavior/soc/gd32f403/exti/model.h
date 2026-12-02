/**
 * \file model.h
 * \brief F403 EXTI write-one-to-clear and Cortex interrupt boundary.
 * \author Nexus Team
 */
#ifndef NX_GD403_EXTI_MODEL_H
#define NX_GD403_EXTI_MODEL_H
#include "gd32f403.h"
#ifdef __cplusplus
extern "C" {
#endif
void gd403_ack(uint32_t flags);
uint32_t gd403_enabled(IRQn_Type irq);
uint32_t gd403_pending(IRQn_Type irq);
uint32_t gd403_active(IRQn_Type irq);
uint32_t gd403_priority(IRQn_Type irq);
void gd403_enable(IRQn_Type irq);
void gd403_disable(IRQn_Type irq);
void gd403_clear(IRQn_Type irq);
void gd403_set_priority(IRQn_Type irq, uint32_t value);
#ifdef __cplusplus
}
#endif
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_SetPriority
#undef NVIC_ClearPendingIRQ
#define NVIC_GetEnableIRQ       gd403_enabled
#define NVIC_GetPendingIRQ      gd403_pending
#define NVIC_GetActive          gd403_active
#define NVIC_GetPriority        gd403_priority
#define NVIC_EnableIRQ          gd403_enable
#define NVIC_DisableIRQ         gd403_disable
#define NVIC_SetPriority        gd403_set_priority
#define NVIC_ClearPendingIRQ    gd403_clear
#define NX_GD32_EXTI_ACK(flags) gd403_ack(flags)
#endif
