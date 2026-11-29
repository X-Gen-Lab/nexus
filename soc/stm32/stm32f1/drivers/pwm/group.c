/**
 * \file            group.c
 * \brief           STM32F103RB TIM3 paired compare-preload commits
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/pwm/group.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_tim.h"
#include "system/platform.h"

#ifndef STM32F103xB
#error "TIM3 PWM group requires the reviewed F103xB layout"
#endif

#ifndef NX_STM32F1_PWM_GROUP_VECTOR_IDLE
#define NX_STM32F1_PWM_GROUP_VECTOR_IDLE()                                     \
    (NVIC_GetEnableIRQ(TIM3_IRQn) == 0U &&                                     \
     NVIC_GetPendingIRQ(TIM3_IRQn) == 0U && NVIC_GetActive(TIM3_IRQn) == 0U)
#endif

#define GROUP_PINS ((uint16_t)((1U << 6U) | (1U << 7U)))
#define GROUP_CRL                                                              \
    (GPIO_CRL_MODE6 | GPIO_CRL_CNF6 | GPIO_CRL_MODE7 | GPIO_CRL_CNF7)
#define GROUP_IDLE   (GPIO_CRL_MODE6_1 | GPIO_CRL_MODE7_1)
#define GROUP_AF     (GROUP_IDLE | GPIO_CRL_CNF6_1 | GPIO_CRL_CNF7_1)
#define GROUP_ENABLE (TIM_CCER_CC1E | TIM_CCER_CC2E)
#define GROUP_PWM                                                              \
    (LL_TIM_OCMODE_PWM1 | TIM_CCMR1_OC1PE | TIM_CCMR1_OC2PE |                  \
     (LL_TIM_OCMODE_PWM1 << (TIM_CCMR1_OC2M_Pos - TIM_CCMR1_OC1M_Pos)))

enum {
    AFIO_OWNER = 1U,
    TIMER_OWNER = 2U,
    READY = 4U,
    FAULT = 8U,
    QUARANTINED = 16U,
    CLOCK_HZ = 8000000U,
    MAX_POLLS = 64U,
    CHANNELS = 2U
};

static bool timer_clock(void) {
    return (RCC->APB1ENR & RCC_APB1ENR_TIM3EN) != 0U;
}

static bool reset_timer(void) {
    return nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM3RST,
                                   RCC_APB1RSTR_TIM3RST) &&
           nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM3RST, 0U);
}

static bool release_afio(nx_stm32f1_pwm_group_t* state) {
    if ((state->effects & AFIO_OWNER) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN, 0U))
            return false;
        state->effects &= (uint8_t)~AFIO_OWNER;
    }
    return true;
}

static bool timer_invariant(const nx_stm32f1_pwm_group_t* state) {
    const nx_stm32f1_pwm_group_config_t* config = state->config;
    const uint32_t dynamic = TIM_CR1_CEN | TIM_CR1_UDIS;
    return timer_clock() && (TIM3->CR1 & ~dynamic) == TIM_CR1_ARPE &&
           TIM3->PSC == CLOCK_HZ / config->tick_hz - 1U &&
           TIM3->ARR == (uint32_t)config->period_ticks - 1U &&
           TIM3->CCMR1 == GROUP_PWM && TIM3->DIER == 0U && TIM3->SMCR == 0U &&
           TIM3->CR2 == 0U && TIM3->CCMR2 == 0U;
}

static bool parked(void) {
    return (GPIOA->CRL & GROUP_CRL) == GROUP_IDLE &&
           (GPIOA->ODR & GROUP_PINS) == 0U && TIM3->CCER == 0U &&
           (TIM3->CR1 & TIM_CR1_CEN) == 0U;
}

/** \brief Park both pins and independently attempt every owned source stop. */
static bool quiet(const nx_stm32f1_pwm_group_t* state) {
    const bool pads =
        nx_stm32f1_pads_apply(&state->pads, GROUP_IDLE, 0U, 0U) == NX_SUCCESS;
    if (!timer_clock())
        return pads;
    const bool outputs = nx_stm32f1_write_masked(&TIM3->CCER, GROUP_ENABLE, 0U);
    const bool counter = nx_stm32f1_write_masked(&TIM3->CR1, TIM_CR1_CEN, 0U);
    if (TIM3->DIER != 0U) {
        NX_STM32F1_WRITE(&TIM3->DIER, 0U);
        nx_arch_dsb();
    }
    return pads && outputs && counter && TIM3->CCER == 0U && TIM3->DIER == 0U;
}

nx_result_t
nx_stm32f1_pwm_group_prepare(nx_stm32f1_pwm_group_t* state,
                             const nx_stm32f1_pwm_group_config_t* config) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || config == NULL || config->period_ticks < 2U ||
        config->tick_hz == 0U || CLOCK_HZ % config->tick_hz != 0U ||
        CLOCK_HZ / config->tick_hz > UINT16_MAX + 1U ||
        config->poll_limit == 0U || config->poll_limit > MAX_POLLS)
        return NX_ERROR_INVALID;
    const uint32_t clock_mask = RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1;
    if (!nx_stm32f1_system_live() ||
        (RCC->CFGR & clock_mask) != RCC_CFGR_SWS_HSI)
        return NX_ERROR_UNSUPPORTED;
    if (state->config != NULL || timer_clock() ||
        (RCC->APB1RSTR & RCC_APB1RSTR_TIM3RST) != 0U ||
        !NX_STM32F1_PWM_GROUP_VECTOR_IDLE())
        return NX_ERROR_BUSY;
    state->config = config;
    if ((RCC->APB2ENR & RCC_APB2ENR_AFIOEN) == 0U) {
        state->effects |= AFIO_OWNER;
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN,
                                     RCC_APB2ENR_AFIOEN))
            return NX_ERROR_IO;
    }
    const bool remapped = (AFIO->MAPR & AFIO_MAPR_TIM3_REMAP) != 0U;
    if (!release_afio(state))
        return NX_ERROR_IO;
    if (remapped) {
        state->config = NULL;
        return NX_ERROR_UNSUPPORTED;
    }
    nx_result_t result =
        nx_stm32f1_pads_capture(&state->pads, GPIOA, GROUP_PINS);
    if (result == NX_SUCCESS)
        result = nx_stm32f1_pads_apply(&state->pads, GROUP_IDLE, 0U, 0U);
    if (result != NX_SUCCESS)
        return result;

    state->effects |= TIMER_OWNER;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM3EN,
                                 RCC_APB1ENR_TIM3EN) ||
        !reset_timer())
        return NX_ERROR_IO;
    LL_TIM_SetPrescaler(TIM3, CLOCK_HZ / config->tick_hz - 1U);
    LL_TIM_SetAutoReload(TIM3, config->period_ticks - 1U);
    LL_TIM_EnableARRPreload(TIM3);
    NX_STM32F1_WRITE(&TIM3->CCMR1, GROUP_PWM);
    nx_arch_dsb();
    if (!timer_invariant(state) || !parked() || TIM3->CCR1 != 0U ||
        TIM3->CCR2 != 0U)
        return NX_ERROR_IO;
    state->effects |= READY;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_pwm_group_close(nx_stm32f1_pwm_group_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    state->effects &= (uint8_t)~READY;
    if ((state->effects & TIMER_OWNER) != 0U) {
        if (!quiet(state) || !reset_timer() ||
            !nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM3EN, 0U))
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~TIMER_OWNER;
    }
    if (!release_afio(state))
        return NX_ERROR_IO;
    const nx_result_t result = nx_stm32f1_pads_restore(&state->pads);
    if (result == NX_SUCCESS) {
        state->config = NULL;
        state->effects = 0U;
    }
    return result;
}

static bool independent(const nx_stm32f1_pwm_group_t* state, const void* value,
                        size_t bytes, size_t alignment) {
    return nx_io_dispatch_span(value, bytes, alignment) &&
           !nx_io_dispatch_overlap(value, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(value, bytes, state->config,
                                   sizeof(*state->config)) &&
           !nx_io_dispatch_overlap(value, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(value, bytes, &nx_stm32f1_pwm_group_ops,
                                   sizeof(nx_stm32f1_pwm_group_ops));
}

static nx_result_t fail_group(nx_stm32f1_pwm_group_t* state) {
    state->effects |= FAULT | QUARANTINED;
    (void)quiet(state);
    return NX_ERROR_IO;
}

static nx_result_t commit(void* context, const nx_pwm_group_frame_t* frame) {
    nx_stm32f1_pwm_group_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & READY) == 0U)
        return NX_ERROR_STATE;
    if (!independent(state, frame, sizeof(*frame),
                     _Alignof(nx_pwm_group_frame_t)) ||
        frame->channel_count != CHANNELS || frame->trigger_ticks != 0U ||
        !independent(state, frame->duty_ticks, CHANNELS * sizeof(uint32_t),
                     _Alignof(uint32_t)))
        return NX_ERROR_INVALID;
    const uint32_t first = frame->duty_ticks[0];
    const uint32_t second = frame->duty_ticks[1];
    if (first > state->config->period_ticks ||
        second > state->config->period_ticks)
        return NX_ERROR_INVALID;
    if (!timer_invariant(state))
        return fail_group(state);
    if ((state->effects & FAULT) != 0U && !parked())
        return NX_ERROR_STATE;

    /* RM0008 15.4.1: UDIS holds every active shadow while TIM3 keeps counting.
     */
    if (!nx_stm32f1_write_masked(&TIM3->CR1, TIM_CR1_UDIS, TIM_CR1_UDIS))
        return fail_group(state);
    LL_TIM_OC_SetCompareCH1(TIM3, first);
    LL_TIM_OC_SetCompareCH2(TIM3, second);
    nx_arch_dsb();
    if (TIM3->CCR1 != first || TIM3->CCR2 != second ||
        !nx_stm32f1_write_masked(&TIM3->CR1, TIM_CR1_UDIS, 0U))
        return fail_group(state);
    state->effects &= (uint8_t)~QUARANTINED;
    return NX_SUCCESS;
}

static bool load_preloads(uint8_t polls) {
    LL_TIM_ClearFlag_UPDATE(TIM3);
    nx_arch_dsb();
    if (LL_TIM_IsActiveFlag_UPDATE(TIM3) != 0U)
        return false;
    NX_STM32F1_WRITE(&TIM3->EGR, TIM_EGR_UG);
    nx_arch_dsb();
    for (unsigned i = 0U; i < polls; ++i) {
        if (LL_TIM_IsActiveFlag_UPDATE(TIM3) != 0U) {
            LL_TIM_ClearFlag_UPDATE(TIM3);
            return true;
        }
    }
    return false;
}

static nx_result_t start(void* context) {
    nx_stm32f1_pwm_group_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & (READY | FAULT)) != READY ||
        !timer_invariant(state) || (TIM3->CR1 & TIM_CR1_UDIS) != 0U)
        return NX_ERROR_STATE;
    if (!parked())
        return NX_ERROR_BUSY;
    if (!load_preloads(state->config->poll_limit))
        return fail_group(state);
    const uint32_t end = state->config->period_ticks - 1U;
    LL_TIM_SetCounter(TIM3, end);
    nx_arch_dsb();
    /* Attach both alternate outputs with one GPIO write, at the cycle end. */
    if (TIM3->CNT != end ||
        !nx_stm32f1_write_masked(&TIM3->CCER, GROUP_ENABLE, GROUP_ENABLE) ||
        !nx_stm32f1_write_masked(&GPIOA->CRL, GROUP_CRL, GROUP_AF) ||
        !nx_stm32f1_write_masked(&TIM3->CR1, TIM_CR1_CEN, TIM_CR1_CEN))
        return fail_group(state);
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    nx_stm32f1_pwm_group_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & READY) == 0U)
        return NX_ERROR_STATE;
    if (quiet(state))
        return NX_SUCCESS;
    state->effects |= FAULT | QUARANTINED;
    return NX_ERROR_IO;
}

static nx_result_t clear_fault(void* context) {
    nx_stm32f1_pwm_group_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & (READY | QUARANTINED)) != READY ||
        !timer_invariant(state) || (TIM3->CR1 & TIM_CR1_UDIS) != 0U)
        return NX_ERROR_STATE;
    if (!parked())
        return NX_ERROR_BUSY;
    state->effects &= (uint8_t)~FAULT;
    return NX_SUCCESS;
}

static nx_result_t group_state(const void* context, nx_pwm_group_state_t* out) {
    const nx_stm32f1_pwm_group_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & READY) == 0U || !timer_clock())
        return NX_ERROR_STATE;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_pwm_group_state_t)))
        return NX_ERROR_INVALID;
    *out = (nx_pwm_group_state_t){
        .period_ticks = state->config->period_ticks,
        .tick_hz = state->config->tick_hz,
        .deadtime_hz = CLOCK_HZ,
        .channel_count = CHANNELS,
        .running = (TIM3->CR1 & TIM_CR1_CEN) != 0U &&
                   TIM3->CCER == GROUP_ENABLE &&
                   (GPIOA->CRL & GROUP_CRL) == GROUP_AF,
        .fault = (state->effects & FAULT) != 0U,
        .quarantined = (state->effects & QUARANTINED) != 0U,
    };
    return NX_SUCCESS;
}

const nx_pwm_group_ops_t nx_stm32f1_pwm_group_ops = {
    .commit = commit,
    .start = start,
    .stop = stop,
    .clear_fault = clear_fault,
    .state = group_state,
};
