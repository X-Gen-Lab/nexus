/**
 * \file model.h
 * \brief Native ADC/timer/DMA registers for finite sampling
 * \author Nexus Team
 */
#ifndef GD_FINITE_MODEL_H
#define GD_FINITE_MODEL_H
#include "gd32f4xx.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* gd_finite_reg(uint32_t address);
void gd_finite_write(volatile uint32_t* reg, uint32_t value);
extern bool gd_finite_irq, gd_finite_pending, gd_finite_active;
extern uint32_t gd_finite_priority;
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(addr)                 (*gd_finite_reg((uint32_t)(addr)))
#define NX_GD_ADC_WRITE(reg, value) gd_finite_write(&(reg), (uint32_t)(value))
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#undef NVIC_ClearPendingIRQ
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#define NVIC_GetEnableIRQ(i)    ((i) == DMA1_Channel0_IRQn && gd_finite_irq)
#define NVIC_GetPendingIRQ(i)   ((i) == DMA1_Channel0_IRQn && gd_finite_pending)
#define NVIC_GetActive(i)       ((i) == DMA1_Channel0_IRQn && gd_finite_active)
#define NVIC_GetPriority(i)     ((void)(i), gd_finite_priority)
#define NVIC_SetPriority(i, v)  ((void)(i), gd_finite_priority = (v))
#define NVIC_ClearPendingIRQ(i) ((void)(i), gd_finite_pending = false)
#define NVIC_EnableIRQ(i)       ((void)(i), gd_finite_irq = true)
#define NVIC_DisableIRQ(i)      ((void)(i), gd_finite_irq = false)
#endif
