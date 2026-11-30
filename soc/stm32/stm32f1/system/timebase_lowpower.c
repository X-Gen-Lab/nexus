/**
 * \file            timebase_lowpower.c
 * \brief           Optional FreeRTOS shallow sleep on the live F1 timebase.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "timebase_lowpower.h"
#include "FreeRTOS.h"
#include "nexus/core/time.h"
#include "private/hardware.h"
#include "system/platform.h"

static uint64_t clock_now(void* context) {
    (void)context;
    return nx_time_now_us();
}

/** \brief Long Idle estimates may wake early within one 16-bit revolution. */
static nx_result_t arm_deadline(void* context, uint64_t deadline) {
    const uint64_t now = nx_time_now_us();
    if (deadline != NX_DEADLINE_NEVER && deadline > now &&
        deadline - now > UINT16_MAX) {
        deadline = now + UINT16_MAX;
    }
    return nx_timebase_arm_deadline(context, deadline);
}

static const nx_timebase_registers_t registers = {
    .tick_control = &SysTick->CTRL,
    .tick_reload = &SysTick->LOAD,
    .tick_value = &SysTick->VAL,
    .pending = &SCB->ICSR,
    .timer_status = &TIM2->SR,
    .timer_interrupts = &TIM2->DIER,
    .timer_compare = &TIM2->CCR1,
    .compare_flag = TIM_SR_CC1IF,
    .compare_interrupt = TIM_DIER_CC1IE,
    .counter_mask = UINT16_MAX,
    .cycles_per_us = configCPU_CLOCK_HZ / 1000000U,
    .full_reload = configCPU_CLOCK_HZ / configTICK_RATE_HZ - 1U,
    .now_us = clock_now,
};
static nx_timebase_lowpower_t state = {.registers = &registers};
static const nx_freertos_lowpower_port_t port = {
    .context = &state,
    .now_us = clock_now,
    .pause_tick = nx_timebase_pause_tick,
    .arm_deadline = arm_deadline,
    .disarm = nx_timebase_disarm,
    .resume_tick = nx_timebase_resume_tick,
};

const nx_freertos_lowpower_port_t* nx_freertos_lowpower_port(void) {
    if (!nx_stm32f1_system_live() || SystemCoreClock != configCPU_CLOCK_HZ ||
        (RCC->APB1ENR & RCC_APB1ENR_TIM2EN) == 0U || TIM2->CR1 != TIM_CR1_CEN ||
        TIM2->SMCR != 0U ||
        TIM2->PSC != NEXUS_CLOCK_APB1_TIMER_HZ / 1000000U - 1U ||
        TIM2->ARR != UINT16_MAX || TIM2->DIER != TIM_DIER_UIE ||
        TIM2->CCMR1 != 0U || TIM2->CCER != 0U ||
        NVIC_GetEnableIRQ(TIM2_IRQn) == 0U) {
        return NULL;
    }
    return &port;
}

bool nx_stm32f1_lowpower_busy(void) {
    return state.paused || state.armed || state.first_short;
}

void nx_stm32f1_lowpower_alarm_irq(void) {
    nx_timebase_alarm_irq(&state);
}

/** \brief Dispatch the locked kernel tick through the phase owner. */
void SysTick_Handler(void);

void SysTick_Handler(void) {
    nx_timebase_tick_irq(&state);
    nx_arch_dsb();
}
