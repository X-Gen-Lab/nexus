/**
 * \file            timer_capture_tim9.c
 * \brief           Direct TIM9 capture with immutable channel selection
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-10
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/timer/stm32f407_timer_advanced.h"
#include "drivers/timer/stm32f407_timer_pins.h"
#include "system/stm32f407_clock.h"
#define NX_CAPTURE_CR1          (TIM9->CR1)
#define NX_CAPTURE_CR2          (TIM9->CR2)
#define NX_CAPTURE_SMCR         (TIM9->SMCR)
#define NX_CAPTURE_PSC          (TIM9->PSC)
#define NX_CAPTURE_ARR          (TIM9->ARR)
#define NX_CAPTURE_CCR1         (TIM9->CCR1)
#define NX_CAPTURE_CCR2         (TIM9->CCR2)
#define NX_CAPTURE_CCR3         (TIM9->CCR3)
#define NX_CAPTURE_CCR4         (TIM9->CCR4)
#define NX_CAPTURE_CCMR1        (TIM9->CCMR1)
#define NX_CAPTURE_CCMR2        (TIM9->CCMR2)
#define NX_CAPTURE_CCER         (TIM9->CCER)
#define NX_CAPTURE_DIER         (TIM9->DIER)
#define NX_CAPTURE_EGR          (TIM9->EGR)
#define NX_CAPTURE_SR           (TIM9->SR)
#define NX_CAPTURE_INITIALIZE   nx_stm32_tim9_timer_capture_initialize
#define NX_CAPTURE_IRQ          nx_stm32_tim9_timer_capture_irq
#define NX_CAPTURE_RELEASE      nx_stm32_tim9_timer_capture_release
#define NX_CAPTURE_OPS          nx_stm32_tim9_timer_capture_ops
#define NX_CAPTURE_HZ           NEXUS_APB2_TIMER_HZ
#define NX_CAPTURE_COUNTER_BITS 16U
#define NX_CAPTURE_CLOCK_READY(channel)                                        \
    ((RCC->APB2ENR & RCC_APB2ENR_TIM9EN) != 0U &&                              \
     (RCC->CFGR & RCC_CFGR_PPRE2) == (NEXUS_CLOCK_CFGR & RCC_CFGR_PPRE2) &&    \
     nx_stm32_capture_pins_ready(TIM9, (channel)))
#define NX_CAPTURE_ACCESS_READY() ((RCC->APB2ENR & RCC_APB2ENR_TIM9EN) != 0U)
#define NX_CAPTURE_CHANNELS       2U
#define NX_CAPTURE_HAS_CR2        0
#define NX_CAPTURE_HAS_SMCR       1
#include "timer_capture/timer_capture_impl.h"
