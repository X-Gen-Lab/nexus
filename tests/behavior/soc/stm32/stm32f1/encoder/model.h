/**
 * \file            model.h
 * \brief           MMIO hooks for the TIM3 encoder tests.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_STM32F1_ENCODER_MODEL_H
#define NEXUS_TEST_STM32F1_ENCODER_MODEL_H

#include "stm32f1xx.h"

#ifdef __cplusplus
extern "C" {
#endif
extern NVIC_Type g_nx_f1_encoder_nvic;
void nx_encoder_model_write(volatile uint32_t* reg, uint32_t value);
void nx_encoder_model_bsrr(GPIO_TypeDef* reg, uint32_t value);
#ifdef __cplusplus
}
#endif

/* CMSIS inlines retain the target address unless their read entry points
 * are replaced too. Back the same register layout with host memory.
 */
#undef NVIC
#define NVIC (&g_nx_f1_encoder_nvic)

static inline uint32_t nx_encoder_model_irq_bit(const volatile uint32_t* bank,
                                                IRQn_Type irq) {
    return (int32_t)irq < 0
               ? 0U
               : (bank[(uint32_t)irq / 32U] >> ((uint32_t)irq % 32U)) & 1U;
}

#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#define NVIC_GetEnableIRQ(irq)  nx_encoder_model_irq_bit(NVIC->ISER, (irq))
#define NVIC_GetPendingIRQ(irq) nx_encoder_model_irq_bit(NVIC->ISPR, (irq))
#define NVIC_GetActive(irq)     nx_encoder_model_irq_bit(NVIC->IABR, (irq))

#undef WRITE_REG
#undef SET_BIT
#undef CLEAR_BIT
#define WRITE_REG(reg, value)            nx_encoder_model_write(&(reg), (uint32_t)(value))
#define SET_BIT(reg, mask)               WRITE_REG((reg), (reg) | (uint32_t)(mask))
#define CLEAR_BIT(reg, mask)             WRITE_REG((reg), (reg) & ~(uint32_t)(mask))
#define NX_STM32F1_WRITE(reg, value)     nx_encoder_model_write((reg), (value))
#define NX_STM32F1_GPIO_BSRR(reg, value) nx_encoder_model_bsrr((reg), (value))
#endif
