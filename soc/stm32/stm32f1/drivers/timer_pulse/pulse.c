/**
 * \file            pulse.c
 * \brief           F103 TIM3 one-pulse and TIM1 update-triggered pulse pair.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "instance.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_tim.h"
#include "system/platform.h"

#if !defined(STM32F103xB)
#error "Selected one-pulse owner requires STM32F103xB"
#endif

#define PULSE_PAD_IDLE UINT32_C(2)
#define PULSE_PAD_AF   UINT32_C(0xA)
#define PULSE_HZ       UINT32_C(1000000)
#define PULSE_PSC      UINT32_C(7)
#define PULSE_CR1      ((uint32_t)(TIM_CR1_OPM | TIM_CR1_URS))
#define MASTER_QUIET   TIM_CR2_MMS_0
#define MASTER_UPDATE  TIM_CR2_MMS_1
#define SLAVE_TRIGGER  (TIM_SMCR_SMS_2 | TIM_SMCR_SMS_1)

_Static_assert(TIM1_UP_IRQn == 25 && TIM3_IRQn == 29,
               "Exact F103 timer update vectors");

typedef struct nx_stm32f1_pulse_hardware {
    TIM_TypeDef* timer;
    volatile uint32_t* enable;
    volatile uint32_t* reset;
    uint32_t enable_mask;
    uint32_t reset_mask;
    uint32_t remap_mask;
    IRQn_Type irq;
    uint8_t pin;
    bool master;
} pulse_hardware_t;

#if defined(NX_STM32F1_TIMER_PULSE_SYNC)
static const pulse_hardware_t tim1 = {
    .timer = TIM1,
    .enable = &RCC->APB2ENR,
    .reset = &RCC->APB2RSTR,
    .enable_mask = RCC_APB2ENR_TIM1EN,
    .reset_mask = RCC_APB2RSTR_TIM1RST,
    .remap_mask = AFIO_MAPR_TIM1_REMAP,
    .irq = TIM1_UP_IRQn,
    .pin = 8U,
    .master = true,
};
#endif
static const pulse_hardware_t tim3 = {
    .timer = TIM3,
    .enable = &RCC->APB1ENR,
    .reset = &RCC->APB1RSTR,
    .enable_mask = RCC_APB1ENR_TIM3EN,
    .reset_mask = RCC_APB1RSTR_TIM3RST,
    .remap_mask = AFIO_MAPR_TIM3_REMAP,
    .irq = TIM3_IRQn,
    .pin = 6U,
};

/* The generated storage and calls use the same ABI for both selections. */
static inline const pulse_hardware_t*
selected_hardware(const nx_stm32f1_timer_pulse_t* state) {
#if defined(NX_STM32F1_TIMER_PULSE_SYNC)
    return state->hardware;
#else
    (void)state;
    return &tim3;
#endif
}

static inline bool uses_trigger(const nx_stm32f1_timer_pulse_t* state) {
#if defined(NX_STM32F1_TIMER_PULSE_SYNC)
    return state->triggered;
#else
    (void)state;
    return false;
#endif
}

enum pulse_effect {
    PULSE_AFIO = 1U,
    PULSE_TIMER = 2U,
    PULSE_PRIORITY = 4U,
    PULSE_LIVE = 8U
};

static bool clock_ready(void) {
    uint32_t clock_mask = RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1;
#if defined(NX_STM32F1_TIMER_PULSE_SYNC)
    clock_mask |= RCC_CFGR_PPRE2;
#endif
    return nx_stm32f1_system_live() &&
           (RCC->CFGR & clock_mask) == RCC_CFGR_SWS_HSI;
}

static bool timer_clocked(const pulse_hardware_t* hw) {
    return (*hw->enable & hw->enable_mask) != 0U &&
           (*hw->reset & hw->reset_mask) == 0U;
}

static bool reset_timer(const pulse_hardware_t* hw) {
    return nx_stm32f1_write_masked(hw->reset, hw->reset_mask, hw->reset_mask) &&
           nx_stm32f1_write_masked(hw->reset, hw->reset_mask, 0U);
}

static uint32_t pin_shift(const pulse_hardware_t* hw) {
    return ((uint32_t)hw->pin % 8U) * 4U;
}

static bool release_afio(nx_stm32f1_timer_pulse_t* state) {
    if ((state->effects & PULSE_AFIO) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN, 0U))
            return false;
        state->effects &= (uint8_t)~PULSE_AFIO;
    }
    return true;
}

static bool independent_span(const nx_stm32f1_timer_pulse_t* state,
                             const void* value, size_t bytes,
                             size_t alignment) {
    return nx_io_dispatch_span(value, bytes, alignment) &&
           !nx_io_dispatch_overlap(value, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(value, bytes,
                                   (const void*)UINT32_C(0x40000000),
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(value, bytes, (const void*)SCS_BASE,
                                   UINT32_C(0x1000));
}

/** \brief Use the preloaded low latch when leaving alternate output. */
static bool connect_pad(const pulse_hardware_t* hw, uint32_t mode) {
    const uint32_t shift = pin_shift(hw);
    volatile uint32_t* reg = hw->pin < 8U ? &GPIOA->CRL : &GPIOA->CRH;
    return (RCC->APB2ENR & RCC_APB2ENR_IOPAEN) != 0U &&
           (GPIOA->ODR & (UINT32_C(1) << hw->pin)) == 0U &&
           nx_stm32f1_write_masked(reg, UINT32_C(0xF) << shift, mode << shift);
}

static bool timer_idle(const pulse_hardware_t* hw) {
    const TIM_TypeDef* timer = hw->timer;
    return timer->DIER == 0U && timer->CR1 == PULSE_CR1 && timer->CCER == 0U &&
           timer->SMCR == 0U &&
           (!hw->master || (timer->CR2 == MASTER_QUIET && timer->BDTR == 0U &&
                            timer->RCR == 0U));
}

static nx_result_t quiet(const nx_stm32f1_timer_pulse_t* state) {
    const pulse_hardware_t* hw = selected_hardware(state);
    TIM_TypeDef* timer = hw->timer;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    NVIC_DisableIRQ(hw->irq);
    const bool clocked = timer_clocked(hw);
    if (uses_trigger(state) && clocked) {
        /* First disarm ITR0 so another UEV cannot restart the stopped timer. */
        NX_STM32F1_WRITE(&timer->SMCR, 0U);
        nx_arch_dsb();
    }
    /* A frozen PWM2 counter may be high. Park the pad before stopping it. */
    bool ok = connect_pad(hw, PULSE_PAD_IDLE) && clocked && timer->SMCR == 0U;
    if (ok) {
        NX_STM32F1_WRITE(&timer->DIER, 0U);
        NX_STM32F1_WRITE(&timer->CR1, PULSE_CR1);
        NX_STM32F1_WRITE(&timer->CCER, 0U);
        nx_arch_dsb();
        if (hw->master) {
            NX_STM32F1_WRITE(&timer->BDTR, 0U);
            /* MMS=Enable would produce an edge if CEN remained set. */
            if (timer->CR1 == PULSE_CR1)
                NX_STM32F1_WRITE(&timer->CR2, MASTER_QUIET);
        }
        ok = timer_idle(hw) && NVIC_GetEnableIRQ(hw->irq) == 0U &&
             NVIC_GetActive(hw->irq) == 0U;
    }
    if (ok) {
        NX_STM32F1_WRITE(&timer->SR, 0U);
        NVIC_ClearPendingIRQ(hw->irq);
        nx_arch_dsb();
        ok = timer->SR == 0U && NVIC_GetPendingIRQ(hw->irq) == 0U;
    }
    nx_arch_irq_restore(saved);
    return ok ? NX_SUCCESS : NX_ERROR_IO;
}

static bool completed(const TIM_TypeDef* timer) {
    return (timer->SR & TIM_SR_UIF) != 0U && timer->CR1 == PULSE_CR1 &&
           timer->CNT == 0U;
}

static bool arm_output(const nx_stm32f1_timer_pulse_t* state, uint32_t width) {
    const pulse_hardware_t* hw = selected_hardware(state);
    TIM_TypeDef* timer = hw->timer;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    const uint32_t mode =
        width == 0U ? LL_TIM_OCMODE_FORCED_INACTIVE : LL_TIM_OCMODE_PWM2;
    const uint32_t compare = width == 0U ? 1U : state->period_ticks - width;
    LL_TIM_OC_SetCompareCH1(timer, compare);
    NX_STM32F1_WRITE(&timer->CCMR1, mode);
    /* TIM1 stays in quiet MMS through UG. URS alone does not block TRGO. */
    NX_STM32F1_WRITE(&timer->EGR, TIM_EGR_UG);
    NX_STM32F1_WRITE(&timer->SR, 0U);
    nx_arch_dsb();
    bool ok = timer_idle(hw) && timer->CNT == 0U && timer->SR == 0U &&
              timer->CCR1 == compare && timer->CCMR1 == mode;
    if (ok) {
        NX_STM32F1_WRITE(&timer->CCER, TIM_CCER_CC1E);
        if (hw->master)
            NX_STM32F1_WRITE(&timer->BDTR, TIM_BDTR_MOE);
        nx_arch_dsb();
        ok = timer->CCER == TIM_CCER_CC1E &&
             (!hw->master || timer->BDTR == TIM_BDTR_MOE) &&
             connect_pad(hw, PULSE_PAD_AF);
    }
    if (ok) {
        NVIC_EnableIRQ(hw->irq);
        NX_STM32F1_WRITE(&timer->DIER, TIM_DIER_UIE);
        nx_arch_dsb();
        ok = NVIC_GetEnableIRQ(hw->irq) != 0U && timer->DIER == TIM_DIER_UIE;
    }
    if (ok && uses_trigger(state)) {
        NX_STM32F1_WRITE(&timer->SMCR, SLAVE_TRIGGER);
        nx_arch_dsb();
        ok = timer->SMCR == SLAVE_TRIGGER;
    } else if (ok) {
        if (hw->master)
            ok = nx_stm32f1_write_masked(&timer->CR2, TIM_CR2_MMS,
                                         MASTER_UPDATE);
        if (ok) {
            NX_STM32F1_WRITE(&timer->CR1, PULSE_CR1 | TIM_CR1_CEN);
            nx_arch_dsb();
            /* A very short valid pulse can finish before this readback. */
            ok = timer->CR1 == (PULSE_CR1 | TIM_CR1_CEN) || completed(timer);
        }
    }
    nx_arch_irq_restore(saved);
    return ok;
}

/** \brief Preserve UIF as hardware evidence and stop repeated IRQ dispatch. */
void nx_stm32f1_timer_pulse_irq(nx_stm32f1_timer_pulse_t* state) {
    if (state != NULL && state->hardware != NULL)
        NVIC_DisableIRQ(selected_hardware(state)->irq);
}

static bool live(const nx_stm32f1_timer_pulse_t* state) {
    return state != NULL && (state->effects & PULSE_LIVE) != 0U;
}

static bool faulted(const nx_stm32f1_timer_pulse_t* state) {
    return state->result == NX_ERROR_IO || state->result == NX_ERROR_STATE;
}

static nx_result_t quarantine(nx_stm32f1_timer_pulse_t* state,
                              nx_result_t error) {
    if (state->result == NX_SUCCESS)
        state->result = error;
    (void)nx_request_transition(&state->active->base, NX_REQUEST_QUARANTINED);
    return error;
}

static nx_result_t submit(void* context, nx_timer_pulse_request_t* request) {
    nx_stm32f1_timer_pulse_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!live(state))
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    if (!independent_span(state, request, sizeof(*request),
                          _Alignof(nx_timer_pulse_request_t)) ||
        request->channel_count != 1U ||
        !independent_span(state, request->width_ticks, sizeof(uint32_t),
                          _Alignof(uint32_t)) ||
        nx_io_dispatch_overlap(request, sizeof(*request), request->width_ticks,
                               sizeof(uint32_t)))
        return NX_ERROR_INVALID;
    const pulse_hardware_t* hw = selected_hardware(state);
    if (!clock_ready() || !timer_clocked(hw) || faulted(state) ||
        !timer_idle(hw) || NVIC_GetEnableIRQ(hw->irq) != 0U ||
        NVIC_GetPendingIRQ(hw->irq) != 0U || NVIC_GetActive(hw->irq) != 0U)
        return NX_ERROR_STATE;
    if (nx_request_state(&request->base) != NX_REQUEST_READY)
        return NX_ERROR_STATE;
    const nx_time_us_t now = nx_time_now_us();
    const uint32_t width = request->width_ticks[0];
    if (width >= state->period_ticks ||
        nx_deadline_expired(request->base.deadline, now))
        return NX_ERROR_INVALID;
    nx_result_t result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS)
        return result;

    state->active = request;
    state->observed_at = now;
    state->result = arm_output(state, width) ? NX_SUCCESS : NX_ERROR_IO;
    return NX_SUCCESS;
}

static nx_result_t service(void* context) {
    nx_stm32f1_timer_pulse_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!live(state))
        return NX_ERROR_STATE;
    nx_timer_pulse_request_t* request = state->active;
    if (request == NULL)
        return NX_SUCCESS;
    const pulse_hardware_t* hw = selected_hardware(state);
    if (!clock_ready() || !timer_clocked(hw)) {
        state->result = NX_ERROR_STATE;
        (void)quiet(state);
        return quarantine(state, NX_ERROR_STATE);
    }
    const nx_time_us_t now = nx_time_now_us();
    if (now < state->observed_at) {
        state->result = NX_ERROR_STATE;
        (void)quiet(state);
        return quarantine(state, NX_ERROR_STATE);
    }
    state->observed_at = now;
    if (state->result == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, now))
        state->result = NX_ERROR_TIMEOUT;
    if (state->result == NX_SUCCESS && !completed(hw->timer))
        return NX_ERROR_BUSY;
    if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE)
        (void)nx_request_transition(&request->base, NX_REQUEST_DRAINING);
    if (quiet(state) != NX_SUCCESS)
        return quarantine(state, NX_ERROR_IO);
    if (state->result == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, nx_time_now_us()))
        state->result = NX_ERROR_TIMEOUT;
    const nx_result_t result = state->result;
    state->active = NULL;
    nx_request_settle(&request->base, result, result == NX_SUCCESS ? 1U : 0U);
    return result;
}

static nx_result_t cancel(void* context, nx_timer_pulse_request_t* request) {
    nx_stm32f1_timer_pulse_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!live(state) || request == NULL || state->active != request)
        return NX_ERROR_STATE;
    if (state->result == NX_SUCCESS)
        state->result = NX_ERROR_CANCELLED;
    return service(state);
}

static nx_result_t stop(void* context) {
    nx_stm32f1_timer_pulse_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!live(state))
        return NX_ERROR_STATE;
    if (state->active != NULL) {
        const nx_result_t result = cancel(state, state->active);
        if (state->active != NULL)
            return result;
    } else if (quiet(state) != NX_SUCCESS) {
        return NX_ERROR_IO;
    }
    state->result = NX_SUCCESS;
    return NX_SUCCESS;
}

static nx_result_t observe(const void* context, nx_timer_pulse_state_t* out) {
    const nx_stm32f1_timer_pulse_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!live(state) || !clock_ready() ||
        !timer_clocked(selected_hardware(state)))
        return NX_ERROR_STATE;
    if (!independent_span(state, out, sizeof(*out),
                          _Alignof(nx_timer_pulse_state_t)))
        return NX_ERROR_INVALID;
    const nx_timer_pulse_request_t* request = state->active;
    if (request != NULL &&
        (nx_io_dispatch_overlap(out, sizeof(*out), request, sizeof(*request)) ||
         nx_io_dispatch_overlap(out, sizeof(*out), request->width_ticks,
                                sizeof(uint32_t))))
        return NX_ERROR_INVALID;
    const TIM_TypeDef* timer = selected_hardware(state)->timer;
    const bool running = (timer->CR1 & TIM_CR1_CEN) != 0U;
    *out = (nx_timer_pulse_state_t){
        .tick_hz = PULSE_HZ,
        .period_ticks = state->period_ticks,
        .channel_count = 1U,
        .armed = uses_trigger(state) && request != NULL && !running &&
                 (timer->SR & (TIM_SR_UIF | TIM_SR_TIF)) == 0U &&
                 timer->SMCR == SLAVE_TRIGGER,
        .running = running,
        .fault = faulted(state),
        .quarantined = request != NULL && nx_request_state(&request->base) ==
                                              NX_REQUEST_QUARANTINED};
    return NX_SUCCESS;
}

const nx_timer_pulse_ops_t nx_stm32f1_timer_pulse_ops = {.submit = submit,
                                                         .cancel = cancel,
                                                         .service = service,
                                                         .stop = stop,
                                                         .state = observe};

nx_result_t nx_stm32f1_timer_pulse_prepare(nx_stm32f1_timer_pulse_t* state,
                                           TIM_TypeDef* timer, bool triggered,
                                           uint32_t tick_hz, uint32_t period,
                                           uint32_t priority) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
#if defined(NX_STM32F1_TIMER_PULSE_SYNC)
    const pulse_hardware_t* hw = timer == TIM1   ? &tim1
                                 : timer == TIM3 ? &tim3
                                                 : NULL;
    if (hw == NULL || (triggered && hw->master))
        return NX_ERROR_INVALID;
#else
    if (timer != TIM3 || triggered)
        return NX_ERROR_INVALID;
    const pulse_hardware_t* hw = &tim3;
#endif
    if (state == NULL || tick_hz != PULSE_HZ || period < 2U ||
        period > UINT32_C(65536) || priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (!clock_ready())
        return NX_ERROR_UNSUPPORTED;
    if (state->effects != 0U || state->pads.registers != NULL ||
        (*hw->enable & hw->enable_mask) != 0U ||
        (*hw->reset & hw->reset_mask) != 0U ||
        NVIC_GetEnableIRQ(hw->irq) != 0U || NVIC_GetPendingIRQ(hw->irq) != 0U ||
        NVIC_GetActive(hw->irq) != 0U)
        return NX_ERROR_BUSY;
    state->hardware = hw;
    state->triggered = triggered;
    if ((RCC->APB2ENR & RCC_APB2ENR_AFIOEN) == 0U) {
        state->effects |= PULSE_AFIO;
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN,
                                     RCC_APB2ENR_AFIOEN))
            return NX_ERROR_IO;
    }
    const bool remapped = (AFIO->MAPR & hw->remap_mask) != 0U;
    if (!release_afio(state))
        return NX_ERROR_IO;
    if (remapped)
        return NX_ERROR_UNSUPPORTED;

    nx_result_t result = nx_stm32f1_pads_capture(
        &state->pads, GPIOA, (uint16_t)(UINT32_C(1) << hw->pin));
    if (result == NX_SUCCESS) {
        const uint32_t idle = PULSE_PAD_IDLE << pin_shift(hw);
        result = nx_stm32f1_pads_apply(&state->pads, hw->pin < 8U ? idle : 0U,
                                       hw->pin < 8U ? 0U : idle, 0U);
    }
    if (result != NX_SUCCESS)
        return result;
    if (!nx_stm32f1_write_masked(hw->enable, hw->enable_mask, hw->enable_mask))
        return NX_ERROR_IO;
    state->effects |= PULSE_TIMER;
    if (!reset_timer(hw))
        return NX_ERROR_IO;

    TIM_TypeDef* registers = hw->timer;
    LL_TIM_SetPrescaler(registers, PULSE_PSC);
    LL_TIM_SetAutoReload(registers, period - 1U);
    NX_STM32F1_WRITE(&registers->CR1, PULSE_CR1);
    if (hw->master &&
        !nx_stm32f1_write_masked(&registers->CR2, TIM_CR2_MMS, MASTER_QUIET))
        return NX_ERROR_IO;
    NX_STM32F1_WRITE(&registers->EGR, TIM_EGR_UG);
    NX_STM32F1_WRITE(&registers->SR, 0U);
    nx_arch_dsb();
    if (!timer_idle(hw) || registers->PSC != PULSE_PSC ||
        registers->ARR != period - 1U || registers->CNT != 0U ||
        registers->SR != 0U)
        return NX_ERROR_IO;

    state->saved_priority = (uint8_t)NVIC_GetPriority(hw->irq);
    state->effects |= PULSE_PRIORITY;
    NVIC_SetPriority(hw->irq, priority);
    if (NVIC_GetPriority(hw->irq) != priority)
        return NX_ERROR_IO;
    state->period_ticks = period;
    state->result = NX_SUCCESS;
    state->effects |= PULSE_LIVE;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_timer_pulse_close(nx_stm32f1_timer_pulse_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    const pulse_hardware_t* hw = selected_hardware(state);
    if (live(state)) {
        const nx_result_t result = stop(state);
        if (result != NX_SUCCESS)
            return result;
        state->effects &= (uint8_t)~PULSE_LIVE;
    }
    if ((state->effects & PULSE_PRIORITY) != 0U) {
        NVIC_SetPriority(hw->irq, state->saved_priority);
        if (NVIC_GetPriority(hw->irq) != state->saved_priority)
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~PULSE_PRIORITY;
    }
    if ((state->effects & PULSE_TIMER) != 0U) {
        if (!reset_timer(hw) ||
            !nx_stm32f1_write_masked(hw->enable, hw->enable_mask, 0U))
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~PULSE_TIMER;
    }
    if (!release_afio(state))
        return NX_ERROR_IO;
    const nx_result_t result = nx_stm32f1_pads_restore(&state->pads);
    if (result == NX_SUCCESS)
        state->hardware = NULL;
    return result;
}
