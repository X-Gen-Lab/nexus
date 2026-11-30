/**
 * \file            sequence_model.h
 * \brief           Side effects of F103 timer and fixed-channel DMA MMIO.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F103_TIM1_SEQUENCE_MODEL_H
#define NEXUS_TEST_F103_TIM1_SEQUENCE_MODEL_H

#include "stm32f1xx.h"

#ifdef __cplusplus
extern "C" {
#endif
void nx_f1_sequence_write(volatile uint32_t* reg, uint32_t value);
uint32_t nx_f1_sequence_irq_enabled(IRQn_Type irq);
uint32_t nx_f1_sequence_irq_pending(IRQn_Type irq);
uint32_t nx_f1_sequence_irq_active(IRQn_Type irq);
uint32_t nx_f1_sequence_irq_priority(IRQn_Type irq);
void nx_f1_sequence_irq_enable(IRQn_Type irq);
void nx_f1_sequence_irq_disable(IRQn_Type irq);
void nx_f1_sequence_irq_clear(IRQn_Type irq);
void nx_f1_sequence_irq_set_priority(IRQn_Type irq, uint32_t priority);
#ifdef __cplusplus
}
#endif

#define NX_STM32F1_WRITE(reg, value) nx_f1_sequence_write((reg), (value))
#define NX_STM32F1_GPIO_BSRR(gpio, value)                                      \
    nx_f1_sequence_write(&(gpio)->BSRR, (value))
#undef WRITE_REG
#define WRITE_REG(reg, value) NX_STM32F1_WRITE(&(reg), (uint32_t)(value))
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_ClearPendingIRQ
#undef NVIC_SetPriority
#define NVIC_GetEnableIRQ    nx_f1_sequence_irq_enabled
#define NVIC_GetPendingIRQ   nx_f1_sequence_irq_pending
#define NVIC_GetActive       nx_f1_sequence_irq_active
#define NVIC_GetPriority     nx_f1_sequence_irq_priority
#define NVIC_EnableIRQ       nx_f1_sequence_irq_enable
#define NVIC_DisableIRQ      nx_f1_sequence_irq_disable
#define NVIC_ClearPendingIRQ nx_f1_sequence_irq_clear
#define NVIC_SetPriority     nx_f1_sequence_irq_set_priority

#endif
