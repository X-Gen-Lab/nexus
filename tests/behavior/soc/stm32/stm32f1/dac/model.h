/**
 * \file            model.h
 * \brief           STM32F1 DAC, GPIO and RCC register model.
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_DAC_MODEL_H
#define NX_STM32F1_DAC_MODEL_H
#include "stm32f1xx.h"

#ifdef __cplusplus
extern "C" {
#endif
extern DAC_TypeDef model_dac;
extern RCC_TypeDef model_rcc;
extern GPIO_TypeDef model_gpio;
#if defined(NX_STM32F1_DAC_TIMED_TEST)
extern TIM_TypeDef model_tim6;
uint32_t f1_dac_model_vector_idle(void);
#endif
void f1_dac_model_write(volatile uint32_t* reg, uint32_t value);
#ifdef __cplusplus
}
#endif

#undef DAC
#undef RCC
#undef GPIOA
#define DAC   (&model_dac)
#define RCC   (&model_rcc)
#define GPIOA (&model_gpio)
#if defined(NX_STM32F1_DAC_TIMED_TEST)
#undef TIM6
#define TIM6                       (&model_tim6)
#define NX_STM32F1_DAC_TIM6_IDLE() (f1_dac_model_vector_idle() != 0U)
#undef WRITE_REG
#define WRITE_REG(reg, value) f1_dac_model_write(&(reg), (uint32_t)(value))
#undef MODIFY_REG
#define MODIFY_REG(reg, mask, value)                                           \
    WRITE_REG(reg, ((reg) & ~(uint32_t)(mask)) | (value))
#undef SET_BIT
#define SET_BIT(reg, bits) MODIFY_REG(reg, 0U, bits)
#undef CLEAR_BIT
#define CLEAR_BIT(reg, bits) MODIFY_REG(reg, bits, 0U)
#endif
#define NX_STM32F1_WRITE(reg, value)                                           \
    f1_dac_model_write((reg), (uint32_t)(value))
#endif
