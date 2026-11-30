/**
 * \file            dma_model.h
 * \brief           F103ZE DAC, TIM6 and DMA2 register and IRQ boundaries
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_DAC_DMA_MODEL_H
#define NX_STM32F1_DAC_DMA_MODEL_H

#include "stm32f1xx.h"

#ifdef __cplusplus
extern "C" {
#endif
void f1_dac_dma_model_write(volatile uint32_t* reg, uint32_t value);
uint32_t f1_dac_dma_model_irq_enabled(IRQn_Type irq);
uint32_t f1_dac_dma_model_irq_pending(IRQn_Type irq);
uint32_t f1_dac_dma_model_irq_active(IRQn_Type irq);
uint32_t f1_dac_dma_model_irq_priority(IRQn_Type irq);
void f1_dac_dma_model_irq_set_priority(IRQn_Type irq, uint32_t priority);
void f1_dac_dma_model_irq_enable(IRQn_Type irq);
void f1_dac_dma_model_irq_disable(IRQn_Type irq);
void f1_dac_dma_model_irq_clear(IRQn_Type irq);
#ifdef __cplusplus
}
#endif

#define NX_STM32F1_WRITE(reg, value)                                           \
    f1_dac_dma_model_write((reg), (uint32_t)(value))
#define NX_STM32F1_IRQ_ENABLED(irq)  f1_dac_dma_model_irq_enabled(irq)
#define NX_STM32F1_IRQ_PENDING(irq)  f1_dac_dma_model_irq_pending(irq)
#define NX_STM32F1_IRQ_ACTIVE(irq)   f1_dac_dma_model_irq_active(irq)
#define NX_STM32F1_IRQ_PRIORITY(irq) f1_dac_dma_model_irq_priority(irq)
#define NX_STM32F1_IRQ_SET_PRIORITY(irq, priority)                             \
    f1_dac_dma_model_irq_set_priority((irq), (priority))
#define NX_STM32F1_IRQ_ENABLE(irq)  f1_dac_dma_model_irq_enable(irq)
#define NX_STM32F1_IRQ_DISABLE(irq) f1_dac_dma_model_irq_disable(irq)
#define NX_STM32F1_IRQ_CLEAR(irq)   f1_dac_dma_model_irq_clear(irq)
#define NX_STM32F1_DAC_TIM6_IDLE()                                             \
    (!NX_STM32F1_IRQ_ENABLED(TIM6_IRQn) &&                                     \
     !NX_STM32F1_IRQ_PENDING(TIM6_IRQn) && !NX_STM32F1_IRQ_ACTIVE(TIM6_IRQn))

#undef WRITE_REG
#define WRITE_REG(reg, value) NX_STM32F1_WRITE(&(reg), (value))
#undef MODIFY_REG
#define MODIFY_REG(reg, mask, value)                                           \
    WRITE_REG(reg, ((reg) & ~(uint32_t)(mask)) | (value))
#undef SET_BIT
#define SET_BIT(reg, bits) MODIFY_REG(reg, 0U, bits)
#undef CLEAR_BIT
#define CLEAR_BIT(reg, bits) MODIFY_REG(reg, bits, 0U)

#endif
