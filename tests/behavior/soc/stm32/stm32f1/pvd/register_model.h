/**
 * \file            register_model.h
 * \brief           F103xB PVD power gate, flags and vector observations.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F1_PVD_REGISTER_MODEL_H
#define NEXUS_TEST_F1_PVD_REGISTER_MODEL_H

#include "stm32f1xx.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
extern RCC_TypeDef nx_pvd_model_rcc;
extern PWR_TypeDef nx_pvd_model_pwr;
extern EXTI_TypeDef nx_pvd_model_exti;
void nx_pvd_model_write(volatile uint32_t* reg, uint32_t value);
uint32_t nx_pvd_model_enabled(void);
uint32_t nx_pvd_model_pending(void);
uint32_t nx_pvd_model_active(void);
uint32_t nx_pvd_model_priority(void);
void nx_pvd_model_set_priority(uint32_t priority);
void nx_pvd_model_enable(void);
void nx_pvd_model_disable(void);
void nx_pvd_model_clear_pending(void);
#ifdef __cplusplus
}
#endif

#undef RCC
#undef PWR
#undef EXTI
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_ClearPendingIRQ
#define RCC                          (&nx_pvd_model_rcc)
#define PWR                          (&nx_pvd_model_pwr)
#define EXTI                         (&nx_pvd_model_exti)
#define NX_STM32F1_WRITE(reg, value) nx_pvd_model_write((reg), (value))
#define NVIC_GetEnableIRQ(irq)       nx_pvd_model_enabled()
#define NVIC_GetPendingIRQ(irq)      nx_pvd_model_pending()
#define NVIC_GetActive(irq)          nx_pvd_model_active()
#define NVIC_GetPriority(irq)        nx_pvd_model_priority()
#define NVIC_SetPriority(irq, value) nx_pvd_model_set_priority(value)
#define NVIC_EnableIRQ(irq)          nx_pvd_model_enable()
#define NVIC_DisableIRQ(irq)         nx_pvd_model_disable()
#define NVIC_ClearPendingIRQ(irq)    nx_pvd_model_clear_pending()
#endif
