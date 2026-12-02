/**
 * \file            nvic_model.h
 * \brief           External NVIC state used by the GD32F403 timer tests
 * \author          Nexus Team
 */
#ifndef NX_GD403_NVIC_MODEL_H
#define NX_GD403_NVIC_MODEL_H
#include "gd32f403.h"
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* gd403_model_reg(uint32_t address);
extern SCB_Type gd403_scb;
extern uint32_t gd403_enabled, gd403_pending, gd403_active, gd403_priority;
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*gd403_model_reg(address))
#undef SCB
#define SCB (&gd403_scb)
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_ClearPendingIRQ
#define NVIC_GetEnableIRQ(irq)       gd403_enabled
#define NVIC_GetPendingIRQ(irq)      gd403_pending
#define NVIC_GetActive(irq)          gd403_active
#define NVIC_GetPriority(irq)        gd403_priority
#define NVIC_SetPriority(irq, value) (gd403_priority = (value))
#define NVIC_EnableIRQ(irq)          (gd403_enabled = 1U)
#define NVIC_DisableIRQ(irq)         (gd403_enabled = 0U)
#define NVIC_ClearPendingIRQ(irq)    (gd403_pending = 0U)
#endif /* NX_GD403_NVIC_MODEL_H */
