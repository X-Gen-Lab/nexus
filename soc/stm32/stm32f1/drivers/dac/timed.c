/**
 * \file            timed.c
 * \brief           STM32F103ZE DAC1 one digital latch per TIM6 pulse
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/dac/timed.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_tim.h"

#if !defined(STM32F103xE) ||                                                   \
    (defined(NX_STM32F1_DAC_CHANNEL) && NX_STM32F1_DAC_CHANNEL != 1)
#error "Timed DAC requires the reviewed F103 high-density channel-one route"
#endif

#ifndef NX_STM32F1_DAC_TIM6_IDLE
#define NX_STM32F1_DAC_TIM6_IDLE()                                             \
    (NVIC_GetEnableIRQ(TIM6_IRQn) == 0U &&                                     \
     NVIC_GetPendingIRQ(TIM6_IRQn) == 0U && NVIC_GetActive(TIM6_IRQn) == 0U)
#endif

#define PULSE_CR1 (TIM_CR1_OPM | TIM_CR1_URS)
#define CLOCKS    (RCC_APB1ENR_DACEN | RCC_APB1ENR_TIM6EN)

enum {
    TIMER_GATE = 1U,
    TIMER_OWNED = 2U,
    READY = 4U,
    RUNNING = 8U,
    PENDING = 16U,
    FAULT = 32U,
    CLOCK_HZ = 8000000U,
    TIMER_HZ = 1000000U,
    TIMER_PSC = CLOCK_HZ / TIMER_HZ - 1U,
    MAX_RATE_HZ = 10000U,
    DIGITAL_GUARD_US = 2U,
    GUARD_POLLS = 64U
};

static bool clocks_live(void) {
    const uint32_t mask = RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1;
    return (RCC->CFGR & mask) == RCC_CFGR_SWS_HSI &&
           (RCC->APB1ENR & CLOCKS) == CLOCKS;
}

static bool timer_idle(void) {
    return TIM6->CR1 == 0U && TIM6->CR2 == 0U && TIM6->DIER == 0U &&
           TIM6->SR == 0U && TIM6->CNT == 0U && TIM6->PSC == 0U &&
           TIM6->ARR == UINT16_MAX;
}

nx_result_t nx_stm32f1_dac_timed_prepare(nx_stm32f1_dac_timed_t* state,
                                         uint16_t idle, bool buffered) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (state->effects != 0U || (RCC->APB1ENR & RCC_APB1ENR_TIM6EN) != 0U ||
        (RCC->APB1RSTR & RCC_APB1RSTR_TIM6RST) != 0U ||
        !NX_STM32F1_DAC_TIM6_IDLE())
        return NX_ERROR_BUSY;
    const nx_result_t result = nx_stm32f1_dac_prepare(
        &state->dac, NX_DAC_FORMAT_U12_RIGHT, idle, buffered);
    if (result != NX_SUCCESS)
        return result;
    state->effects |= TIMER_GATE;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM6EN,
                                 RCC_APB1ENR_TIM6EN))
        return NX_ERROR_IO;
    if (!timer_idle())
        return NX_ERROR_BUSY;
    state->effects |= TIMER_OWNED | READY;
    return NX_SUCCESS;
}

/** \brief Withdraw the timer and the DAC event gate before reusing DHR. */
static bool disarm(void) {
    const bool stopped = (RCC->APB1ENR & RCC_APB1ENR_TIM6EN) != 0U &&
                         nx_stm32f1_write_masked(&TIM6->CR1, TIM_CR1_CEN, 0U);
    const bool disabled = (RCC->APB1ENR & RCC_APB1ENR_DACEN) != 0U &&
                          nx_stm32f1_write_masked(&DAC->CR, DAC_CR_TEN1, 0U);
    return stopped && disabled && TIM6->DIER == 0U;
}

nx_result_t nx_stm32f1_dac_timed_close(nx_stm32f1_dac_timed_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    if ((state->effects & TIMER_OWNED) != 0U) {
        if (!disarm() ||
            !nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM6RST,
                                     RCC_APB1RSTR_TIM6RST) ||
            !nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM6RST,
                                     0U) ||
            !timer_idle()) {
            state->effects |= FAULT;
            return NX_ERROR_IO;
        }
        state->effects &= (uint8_t) ~(TIMER_OWNED | READY | RUNNING | PENDING);
    }
    if ((state->effects & TIMER_GATE) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM6EN, 0U))
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~TIMER_GATE;
    }
    const nx_result_t result = nx_stm32f1_dac_close(&state->dac);
    if (result == NX_SUCCESS)
        *state = (nx_stm32f1_dac_timed_t){0};
    return result;
}

static bool independent(const nx_stm32f1_dac_timed_t* state, const void* out,
                        size_t bytes, size_t alignment) {
    return nx_io_dispatch_span(out, bytes, alignment) &&
           !nx_io_dispatch_overlap(out, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(out, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(out, bytes, TIM6, sizeof(*TIM6)) &&
           !nx_io_dispatch_overlap(out, bytes, DAC, sizeof(*DAC));
}

static nx_result_t info(const void* context, nx_dac_info_t* out) {
    const nx_stm32f1_dac_timed_t* state = context;
    if (state == NULL || (state->effects & READY) == 0U)
        return NX_ERROR_STATE;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_dac_info_t)))
        return NX_ERROR_INVALID;
    const nx_result_t result = nx_stm32f1_dac_ops.info(&state->dac, out);
    if (result == NX_SUCCESS)
        out->timer_trigger = true;
    return result;
}

static uint32_t dac_control(const nx_stm32f1_dac_timed_t* state) {
    return DAC_CR_EN1 | DAC_CR_TEN1 | (state->dac.buffered ? 0U : DAC_CR_BOFF1);
}

static bool pulse_ready(const nx_stm32f1_dac_timed_t* state) {
    return clocks_live() && (TIM6->CR1 & ~(uint32_t)TIM_CR1_CEN) == PULSE_CR1 &&
           TIM6->CR2 == TIM_CR2_MMS_1 && TIM6->DIER == 0U &&
           TIM6->PSC == TIMER_PSC && TIM6->ARR == state->reload &&
           DAC->CR == dac_control(state);
}

static nx_result_t failed(nx_stm32f1_dac_timed_t* state) {
    state->effects |= FAULT;
    (void)disarm();
    return NX_ERROR_IO;
}

static nx_result_t start(void* context, uint32_t hz, nx_time_us_t deadline) {
    nx_stm32f1_dac_timed_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & (READY | FAULT)) != READY)
        return NX_ERROR_STATE;
    if ((state->effects & RUNNING) != 0U)
        return NX_ERROR_BUSY;
    if (hz == 0U || hz > MAX_RATE_HZ || TIMER_HZ % hz != 0U ||
        TIMER_HZ / hz > UINT16_MAX + 1U)
        return NX_ERROR_UNSUPPORTED;
    if (!clocks_live() || (TIM6->CR1 & TIM_CR1_CEN) != 0U || TIM6->DIER != 0U ||
        !NX_STM32F1_DAC_TIM6_IDLE())
        return NX_ERROR_IO;
    const nx_result_t started =
        nx_stm32f1_dac_ops.start(&state->dac, 0U, deadline);
    if (started != NX_SUCCESS)
        return started;

    state->reload = (uint16_t)(TIMER_HZ / hz - 1U);
    /* Prime PSC with no DAC trigger. TSEL=000 stays unchanged while EN1=1. */
    NX_STM32F1_WRITE(&TIM6->CR1, PULSE_CR1);
    LL_TIM_SetTriggerOutput(TIM6, LL_TIM_TRGO_ENABLE);
    LL_TIM_SetPrescaler(TIM6, TIMER_PSC);
    LL_TIM_SetAutoReload(TIM6, state->reload);
    NX_STM32F1_WRITE(&TIM6->EGR, TIM_EGR_UG);
    NX_STM32F1_WRITE(&TIM6->SR, 0U);
    LL_TIM_SetTriggerOutput(TIM6, LL_TIM_TRGO_UPDATE);
    nx_arch_dsb();
    if (!nx_stm32f1_write_masked(&DAC->CR, DAC_CR_TEN1, DAC_CR_TEN1) ||
        !pulse_ready(state) || TIM6->SR != 0U)
        return failed(state);
    if (nx_deadline_expired(deadline, nx_time_now_us())) {
        state->effects |= FAULT;
        return disarm() ? NX_ERROR_TIMEOUT : NX_ERROR_IO;
    }
    state->effects |= RUNNING;
    return NX_SUCCESS;
}

static nx_result_t write(void* context, uint8_t channel, uint16_t code) {
    nx_stm32f1_dac_timed_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & (RUNNING | FAULT)) != RUNNING)
        return NX_ERROR_STATE;
    if (channel != NX_DAC_CHANNEL_1)
        return NX_ERROR_PERMISSION;
    if (code > 4095U)
        return NX_ERROR_INVALID;
    if (!pulse_ready(state))
        return failed(state);
    if ((state->effects & PENDING) != 0U) {
        const nx_time_us_t now = nx_time_now_us();
        /* Both timers share the 8 MHz clock and run at a 1 MHz tick. Two
         * extra ticks cover the three APB cycles and timestamp quantization. */
        if ((TIM6->CR1 & TIM_CR1_CEN) != 0U || (TIM6->SR & TIM_SR_UIF) == 0U ||
            now - state->pulse_started <
                (uint32_t)state->reload + 1U + DIGITAL_GUARD_US)
            return NX_ERROR_BUSY;
        if (DAC->DOR1 != state->expected)
            return failed(state);
    }

    NX_STM32F1_WRITE(&TIM6->SR, 0U);
    LL_TIM_SetCounter(TIM6, 0U);
    /* The approved fixed register already accepts native 12-bit right codes. */
    NX_STM32F1_WRITE(&DAC->DHR12R1, code);
    nx_arch_dsb();
    if (TIM6->SR != 0U || TIM6->CNT != 0U || DAC->DHR12R1 != code)
        return failed(state);
    NX_STM32F1_WRITE(&TIM6->CR1, PULSE_CR1 | TIM_CR1_CEN);
    nx_arch_dsb();
    if (!pulse_ready(state) ||
        ((TIM6->CR1 & TIM_CR1_CEN) == 0U && (TIM6->SR & TIM_SR_UIF) == 0U))
        return failed(state);
    state->pulse_started = nx_time_now_us();
    state->expected = code;
    state->effects |= PENDING;
    return NX_SUCCESS;
}

static nx_result_t stop(void* context, nx_time_us_t deadline) {
    nx_stm32f1_dac_timed_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & READY) == 0U)
        return NX_ERROR_STATE;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (!disarm()) {
        state->effects |= FAULT;
        return NX_ERROR_IO;
    }
    state->effects &= (uint8_t) ~(RUNNING | PENDING);
    /* A trigger accepted just before withdrawal may still update DOR. */
    const nx_time_us_t cleared = nx_time_now_us();
    for (unsigned poll = 0U; poll < GUARD_POLLS; ++poll) {
        const nx_time_us_t now = nx_time_now_us();
        if (nx_deadline_expired(deadline, now))
            break;
        if (now - cleared >= DIGITAL_GUARD_US) {
            const nx_result_t result =
                nx_stm32f1_dac_ops.stop(&state->dac, deadline);
            if (result == NX_SUCCESS)
                state->effects &= (uint8_t)~FAULT;
            else
                state->effects |= FAULT;
            return result;
        }
    }
    state->effects |= FAULT;
    return NX_ERROR_TIMEOUT;
}

static nx_result_t snapshot(const void* context, nx_dac_state_t* out) {
    const nx_stm32f1_dac_timed_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || (state->effects & READY) == 0U || !clocks_live())
        return NX_ERROR_STATE;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_dac_state_t)))
        return NX_ERROR_INVALID;
    const bool enabled = (DAC->CR & DAC_CR_EN1) != 0U;
    const bool running = (state->effects & (RUNNING | FAULT)) == RUNNING;
    *out = (nx_dac_state_t){
        .output_codes = {enabled ? (uint16_t)DAC->DOR1 : 0U, 0U},
        .timer_clock_hz = CLOCK_HZ,
        .trigger_divisor =
            running ? (TIMER_PSC + 1U) * ((uint32_t)state->reload + 1U) : 0U,
        .enabled_channels = enabled ? NX_DAC_CHANNEL_1 : 0U,
        .running = running,
        .faulted = (state->effects & FAULT) != 0U,
        .code_bits = 12U,
    };
    return NX_SUCCESS;
}

const nx_dac_ops_t nx_stm32f1_dac_timed_ops = {
    .info = info,
    .write = write,
    .start = start,
    .stop = stop,
    .state = snapshot,
};
