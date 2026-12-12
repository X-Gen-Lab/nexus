/**
 * \file            dma.c
 * \brief           Finite F103ZE DAC1 playback on TIM6 and DMA2 channel 3.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/dac/dma.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "system/platform.h"
#include <string.h>

#if !defined(STM32F103xE) ||                                                   \
    (defined(NX_STM32F1_DAC_CHANNEL) && NX_STM32F1_DAC_CHANNEL != 1)
#error "Finite DAC DMA requires the reviewed F103 high-density DAC1 route"
#endif

#ifndef NX_STM32F1_IRQ_ENABLED
#define NX_STM32F1_IRQ_ENABLED(irq)  NVIC_GetEnableIRQ(irq)
#define NX_STM32F1_IRQ_PENDING(irq)  NVIC_GetPendingIRQ(irq)
#define NX_STM32F1_IRQ_ACTIVE(irq)   NVIC_GetActive(irq)
#define NX_STM32F1_IRQ_PRIORITY(irq) NVIC_GetPriority(irq)
#define NX_STM32F1_IRQ_SET_PRIORITY(irq, priority)                             \
    NVIC_SetPriority(irq, priority)
#define NX_STM32F1_IRQ_ENABLE(irq)  NVIC_EnableIRQ(irq)
#define NX_STM32F1_IRQ_DISABLE(irq) NVIC_DisableIRQ(irq)
#define NX_STM32F1_IRQ_CLEAR(irq)   NVIC_ClearPendingIRQ(irq)
#endif

#define DAC_IRQ    DMA2_Channel3_IRQn
#define DAC_LANE   DMA2_Channel3
#define LANE_FLAGS (DMA_ISR_TCIF3 | DMA_ISR_HTIF3 | DMA_ISR_TEIF3)
#define END_FLAGS  (DMA_ISR_TCIF3 | DMA_ISR_TEIF3)
#define DMA_CONTROL                                                            \
    (DMA_CCR_MSIZE_0 | DMA_CCR_PSIZE_1 | DMA_CCR_MINC | DMA_CCR_DIR |          \
     DMA_CCR_PL_1 | DMA_CCR_TCIE | DMA_CCR_TEIE)
#define OUTPUT_CLOCKS (RCC_APB1ENR_DACEN | RCC_APB1ENR_TIM6EN)

enum { PLAYING, TAIL, DRAIN };
enum { NO_RESTART, RESTART_DISABLED, RESTART_ENABLED };
enum {
    APB_HZ = 8000000U,
    TIMER_HZ = 1000000U,
    TIMER_PSC = APB_HZ / TIMER_HZ - 1U,
    MAX_RATE_HZ = 10000U,
    DIGITAL_GUARD_US = 2U,
    DRAIN_US = 200U
};

static bool dma_clocked(void) {
    return (RCC->AHBENR & RCC_AHBENR_DMA2EN) != 0U;
}

static bool dac_in_reset(void) {
    return (RCC->APB1RSTR & RCC_APB1RSTR_DACRST) != 0U;
}

static bool clocks_live(void) {
    return nx_stm32f1_system_live() && dma_clocked() &&
           (RCC->APB1ENR & OUTPUT_CLOCKS) == OUTPUT_CLOCKS &&
           (RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1)) ==
               RCC_CFGR_SWS_HSI;
}

static bool vector_idle(void) {
    return !NX_STM32F1_IRQ_ENABLED(DAC_IRQ) &&
           !NX_STM32F1_IRQ_PENDING(DAC_IRQ) && !NX_STM32F1_IRQ_ACTIVE(DAC_IRQ);
}

static bool lane_idle(void) {
    return (DAC_LANE->CCR | DAC_LANE->CNDTR | DAC_LANE->CPAR | DAC_LANE->CMAR |
            (DMA2->ISR & LANE_FLAGS)) == 0U;
}

nx_result_t
nx_stm32f1_dac_dma_prepare(nx_stm32f1_dac_dma_t* state,
                           const nx_stm32f1_dac_dma_config_t* config) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || config == NULL || config->regions == NULL ||
        config->region_count == 0U ||
        config->priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (state->vector_owned || state->dma_gate_added || !vector_idle())
        return NX_ERROR_BUSY;
    const nx_result_t prepared = nx_stm32f1_dac_timed_prepare(
        &state->output, config->idle, config->buffered);
    if (prepared != NX_SUCCESS)
        return prepared;
    if (!dma_clocked()) {
        state->dma_gate_added = true;
        if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA2EN,
                                     RCC_AHBENR_DMA2EN))
            return NX_ERROR_IO;
    }
    if (!lane_idle())
        return NX_ERROR_BUSY;

    state->saved_priority = (uint8_t)NX_STM32F1_IRQ_PRIORITY(DAC_IRQ);
    state->vector_owned = true;
    NX_STM32F1_IRQ_SET_PRIORITY(DAC_IRQ, config->priority);
    nx_arch_dsb();
    if (NX_STM32F1_IRQ_PRIORITY(DAC_IRQ) != config->priority)
        return NX_ERROR_IO;
    state->config = config;
    return NX_SUCCESS;
}

static bool independent(const nx_stm32f1_dac_dma_t* state, const void* data,
                        size_t bytes, size_t alignment) {
    const nx_dac_tx_request_t* request = state->request;
    return nx_io_dispatch_span(data, bytes, alignment) &&
           !nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(data, bytes, state->config,
                                   sizeof(*state->config)) &&
           !nx_io_dispatch_overlap(data, bytes, state->config->regions,
                                   state->config->region_count *
                                       sizeof(*state->config->regions)) &&
           (request == NULL ||
            (!nx_io_dispatch_overlap(data, bytes, request, sizeof(*request)) &&
             !nx_io_dispatch_overlap(data, bytes, request->data,
                                     request->length)));
}

static bool pause(uint32_t gates) {
    const uint32_t clocked = RCC->APB1ENR;
    const bool timer_off = (clocked & RCC_APB1ENR_TIM6EN) != 0U &&
                           nx_stm32f1_write_masked(&TIM6->CR1, TIM_CR1_CEN, 0U);
    const bool request_off = (clocked & RCC_APB1ENR_DACEN) != 0U &&
                             !dac_in_reset() &&
                             nx_stm32f1_write_masked(&DAC->CR, gates, 0U);
    return timer_off && request_off && TIM6->DIER == 0U;
}

static uint32_t output_control(const nx_stm32f1_dac_dma_t* state) {
    return DAC_CR_EN1 | (state->config->buffered ? 0U : DAC_CR_BOFF1);
}

/** \brief Keep timeout and cancellation ownership until the endpoint joins. */
static void begin_drain(nx_stm32f1_dac_dma_t* state, nx_result_t result,
                        nx_time_us_t now) {
    if (state->phase != DRAIN) {
        (void)pause(DAC_CR_DMAEN1 | DAC_CR_TEN1);
        state->phase = DRAIN;
        state->terminal = result;
        state->check_at = 0U;
        /* Expire the grace period without bypassing the DAC latch guard. */
        if (nx_deadline_finite_after(now, DRAIN_US, &state->drain_deadline) !=
            NX_SUCCESS)
            state->drain_deadline = 0U;
        (void)nx_request_transition(&state->request->base, NX_REQUEST_DRAINING);
    } else if (result == NX_ERROR_IO) {
        state->terminal = NX_ERROR_IO;
    }
}

void nx_stm32f1_dac_dma_irq(nx_stm32f1_dac_dma_t* state) {
    if (state == NULL || state->config == NULL || !dma_clocked())
        return;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    const uint32_t events = DMA2->ISR & LANE_FLAGS;
    if ((events & END_FLAGS) != 0U) {
        state->dma_events |= events;
        const uint32_t gates = (events & DMA_ISR_TEIF3) != 0U
                                   ? DAC_CR_DMAEN1 | DAC_CR_TEN1
                                   : DAC_CR_DMAEN1;
        if (!pause(gates) || !clocks_live())
            state->dma_events |= DMA_ISR_TEIF3;
        NX_STM32F1_IRQ_DISABLE(DAC_IRQ);
    }
    /* ES0340 §2.4.1 requires specific flags while the lane is active. */
    NX_STM32F1_WRITE(&DMA2->IFCR, events);
    nx_arch_dsb();
    nx_arch_irq_restore(saved);
}

static nx_result_t start_playback(nx_stm32f1_dac_dma_t* state) {
    const nx_dac_tx_request_t* request = state->request;
    const nx_time_us_t deadline = request->base.deadline;
    nx_result_t result = nx_stm32f1_dac_ops.stop(&state->output.dac, deadline);
    if (result != NX_SUCCESS)
        return result;

    /* Clock gating cannot prove that an old request has been discarded.
     * Reset the whole DAC while the exclusive timer and DMA lane are idle. */
    state->restart =
        (DAC->CR & DAC_CR_EN1) != 0U ? RESTART_ENABLED : RESTART_DISABLED;
    const bool asserted = nx_stm32f1_write_masked(
        &RCC->APB1RSTR, RCC_APB1RSTR_DACRST, RCC_APB1RSTR_DACRST);
    const bool released =
        nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_DACRST, 0U);
    if (!asserted || !released || (DAC->CR | DAC->DHR12R1 | DAC->DOR1) != 0U)
        return NX_ERROR_IO;
    result = nx_stm32f1_dac_ops.start(&state->output.dac, 0U, deadline);
    if (result != NX_SUCCESS)
        return result;
    state->restart = NO_RESTART;

    /* Prime PSC with DAC triggering disabled, then select natural updates. */
    NX_STM32F1_WRITE(&TIM6->CR1, TIM_CR1_URS);
    NX_STM32F1_WRITE(&TIM6->CR2, TIM_CR2_MMS_0);
    NX_STM32F1_WRITE(&TIM6->PSC, TIMER_PSC);
    NX_STM32F1_WRITE(&TIM6->ARR, state->reload);
    NX_STM32F1_WRITE(&TIM6->EGR, TIM_EGR_UG);
    NX_STM32F1_WRITE(&TIM6->SR, 0U);
    NX_STM32F1_WRITE(&TIM6->CR2, TIM_CR2_MMS_1);

    const uint32_t count = (uint32_t)(request->length / sizeof(uint16_t));
    const uint32_t source = (uint32_t)(uintptr_t)request->data;
    const uint32_t destination = (uint32_t)(uintptr_t)&DAC->DHR12R1;
    /* RM0008 §12.5 requires a word write. Table 76 zero-extends each frame. */
    NX_STM32F1_WRITE(&DAC_LANE->CPAR, destination);
    NX_STM32F1_WRITE(&DAC_LANE->CMAR, source);
    NX_STM32F1_WRITE(&DAC_LANE->CNDTR, count);
    NX_STM32F1_WRITE(&DAC_LANE->CCR, DMA_CONTROL);
    nx_arch_dsb();
    if (TIM6->CR1 != TIM_CR1_URS || TIM6->CR2 != TIM_CR2_MMS_1 ||
        TIM6->DIER != 0U || TIM6->PSC != TIMER_PSC ||
        TIM6->ARR != state->reload || TIM6->CNT != 0U || TIM6->SR != 0U ||
        DAC_LANE->CCR != DMA_CONTROL || DAC_LANE->CNDTR != count ||
        DAC_LANE->CMAR != source || DAC_LANE->CPAR != destination)
        return NX_ERROR_IO;
    state->count_live = true;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (!nx_stm32f1_write_masked(&DAC_LANE->CCR, DMA_CCR_EN, DMA_CCR_EN))
        return NX_ERROR_IO;
    NX_STM32F1_IRQ_ENABLE(DAC_IRQ);
    nx_arch_dsb();
    if (!NX_STM32F1_IRQ_ENABLED(DAC_IRQ) ||
        !nx_stm32f1_write_masked(&DAC->CR, DAC_CR_TEN1 | DAC_CR_DMAEN1,
                                 DAC_CR_TEN1 | DAC_CR_DMAEN1) ||
        !nx_stm32f1_write_masked(&TIM6->CR1, TIM_CR1_CEN, TIM_CR1_CEN))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}

static nx_result_t submit(void* context, nx_dac_tx_request_t* request) {
    nx_stm32f1_dac_dma_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL || state->terminal == NX_ERROR_IO ||
        !clocks_live() || dac_in_reset())
        return NX_ERROR_STATE;
    if (state->request != NULL)
        return NX_ERROR_BUSY;
    if (!independent(state, request, sizeof(*request),
                     _Alignof(nx_dac_tx_request_t)))
        return NX_ERROR_INVALID;
    if (request->length == 0U || request->length % sizeof(uint16_t) != 0U ||
        request->length / sizeof(uint16_t) > UINT16_MAX ||
        !independent(state, request->data, request->length,
                     _Alignof(uint16_t)) ||
        nx_io_dispatch_overlap(request->data, request->length, request,
                               sizeof(*request)) ||
        request->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    const uint32_t rate = request->trigger_hz;
    if (rate == 0U || rate > MAX_RATE_HZ || TIMER_HZ % rate != 0U ||
        TIMER_HZ / rate > UINT16_MAX + 1U)
        return NX_ERROR_UNSUPPORTED;
    nx_result_t result = nx_dma_buffer_validate(
        state->config->regions, state->config->region_count, request->data,
        request->length, _Alignof(uint16_t), NX_DMA_TO_DEVICE);
    if (result != NX_SUCCESS)
        return result;
    if ((uintptr_t)request->data > UINT32_MAX ||
        request->length - 1U > UINT32_MAX - (uintptr_t)request->data)
        return NX_ERROR_PERMISSION;
    if (nx_deadline_expired(request->base.deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    const uint32_t control = DAC->CR;
    if (!lane_idle() || !vector_idle() || (TIM6->CR1 & TIM_CR1_CEN) != 0U ||
        TIM6->DIER != 0U || (control != 0U && control != output_control(state)))
        return NX_ERROR_BUSY;

    result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS)
        return result;
    state->request = request;
    state->phase = PLAYING;
    state->terminal = NX_SUCCESS;
    state->dma_events = 0U;
    state->transferred = 0U;
    state->reload = (uint16_t)(TIMER_HZ / rate - 1U);
    memcpy(&state->last_code,
           (const uint8_t*)request->data + request->length - sizeof(uint16_t),
           sizeof(uint16_t));
    result = start_playback(state);
    if (result != NX_SUCCESS) {
        const nx_arch_irq_state_t saved = nx_arch_irq_save();
        begin_drain(state, result == NX_ERROR_TIMEOUT ? result : NX_ERROR_IO,
                    nx_time_now_us());
        nx_arch_irq_restore(saved);
    }
    return NX_SUCCESS;
}

/** \brief Use one fresh update with DMA requests off to consume the last DHR.
 */
static bool arm_tail(nx_stm32f1_dac_dma_t* state) {
    if (!pause(DAC_CR_DMAEN1) || DAC_LANE->CNDTR != 0U ||
        DAC->DHR12R1 != state->last_code ||
        DAC->CR != (output_control(state) | DAC_CR_TEN1) ||
        TIM6->CR2 != TIM_CR2_MMS_1 || TIM6->PSC != TIMER_PSC ||
        TIM6->ARR != state->reload)
        return false;
    NX_STM32F1_IRQ_DISABLE(DAC_IRQ);
    NX_STM32F1_WRITE(&TIM6->CR1, TIM_CR1_URS | TIM_CR1_OPM);
    NX_STM32F1_WRITE(&TIM6->CNT, 0U);
    NX_STM32F1_WRITE(&TIM6->SR, 0U);
    nx_arch_dsb();
    if (TIM6->CR1 != (TIM_CR1_URS | TIM_CR1_OPM) || TIM6->CNT != 0U ||
        TIM6->SR != 0U ||
        !nx_stm32f1_write_masked(&TIM6->CR1, TIM_CR1_CEN, TIM_CR1_CEN))
        return false;
    /* A floor-microsecond timestamp needs two ticks to cover three APB cycles.
     */
    return nx_deadline_finite_after(nx_time_now_us(),
                                    (uint32_t)state->reload + 1U +
                                        DIGITAL_GUARD_US,
                                    &state->check_at) == NX_SUCCESS;
}

static bool withdraw(nx_stm32f1_dac_dma_t* state, nx_time_us_t now) {
    NX_STM32F1_IRQ_DISABLE(DAC_IRQ);
    if (!clocks_live() ||
        (dac_in_reset() &&
         (state->restart == NO_RESTART ||
          !nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_DACRST, 0U))))
        return false;
    if (!pause(DAC_CR_DMAEN1 | DAC_CR_TEN1) ||
        !nx_stm32f1_write_masked(&DAC_LANE->CCR, DMA_CCR_EN, 0U))
        return false;

    /* A trigger accepted before gating can still update DOR. */
    if (state->check_at == 0U &&
        nx_deadline_finite_after(nx_time_now_us(), DIGITAL_GUARD_US,
                                 &state->check_at) != NX_SUCCESS)
        return false;
    if (now < state->check_at)
        return false;

    const uint32_t remaining = DAC_LANE->CNDTR;
    nx_arch_dsb();
    if (remaining != DAC_LANE->CNDTR)
        return false;
    if (state->count_live) {
        const size_t count = state->request->length / sizeof(uint16_t);
        if (remaining > count)
            state->terminal = NX_ERROR_IO;
        else
            state->transferred = (count - remaining) * sizeof(uint16_t);
        state->count_live = false;
    }
    if (((state->dma_events | DMA2->ISR) & DMA_ISR_TEIF3) != 0U)
        state->terminal = NX_ERROR_IO;
    NX_STM32F1_WRITE(&DAC_LANE->CCR, 0U);
    NX_STM32F1_WRITE(&DAC_LANE->CMAR, 0U);
    NX_STM32F1_WRITE(&DAC_LANE->CPAR, 0U);
    NX_STM32F1_WRITE(&DAC_LANE->CNDTR, 0U);
    NX_STM32F1_WRITE(&DMA2->IFCR, LANE_FLAGS);
    NX_STM32F1_IRQ_CLEAR(DAC_IRQ);
    nx_arch_dsb();
    if (!lane_idle() || !vector_idle())
        return false;
    const uint32_t current = DAC->CR;
    if (state->terminal == NX_SUCCESS ||
        ((current & DAC_CR_EN1) == 0U && state->restart != RESTART_ENABLED)) {
        state->restart = NO_RESTART;
        return true;
    }

    /* Restore the previously enabled converter if its restart failed. */
    const uint32_t control = output_control(state);
    const bool restore_output =
        state->restart == RESTART_ENABLED && current == 0U;
    if (current != control && !restore_output)
        return false;
    const uint16_t idle = state->config->idle;
    NX_STM32F1_WRITE(&DAC->DHR12R1, idle);
    nx_arch_dsb();
    if (DAC->DHR12R1 != idle ||
        (restore_output && !nx_stm32f1_write_masked(
                               &DAC->CR, DAC_CR_EN1 | DAC_CR_BOFF1, control)) ||
        DAC->DOR1 != idle)
        return false;
    state->restart = NO_RESTART;
    return true;
}

static void service(void* context) {
    nx_stm32f1_dac_dma_t* state = context;
    nx_dac_tx_request_t* request = state->request;
    if (!nx_stm32f1_cold_context() || request == NULL)
        return;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    if (!clocks_live() ||
        ((state->dma_events | DMA2->ISR) & DMA_ISR_TEIF3) != 0U) {
        begin_drain(state, NX_ERROR_IO, now);
    } else if (state->phase != DRAIN &&
               nx_deadline_expired(request->base.deadline, now)) {
        begin_drain(state, NX_ERROR_TIMEOUT, now);
    } else if (state->phase == PLAYING &&
               ((state->dma_events | DMA2->ISR) & DMA_ISR_TCIF3) != 0U) {
        if (arm_tail(state))
            state->phase = TAIL;
        else
            begin_drain(state, NX_ERROR_IO, now);
    } else if (state->phase == TAIL && now >= state->check_at) {
        const bool latched = (TIM6->CR1 & TIM_CR1_CEN) == 0U &&
                             (TIM6->SR & TIM_SR_UIF) != 0U &&
                             DAC->DOR1 == state->last_code;
        begin_drain(state, latched ? NX_SUCCESS : NX_ERROR_IO, now);
    }
    const bool draining = state->phase == DRAIN;
    const bool withdrawn = draining && withdraw(state, now);
    nx_arch_irq_restore(saved);

    if (!draining)
        return;
    if (!withdrawn) {
        if (nx_deadline_expired(state->drain_deadline, now))
            (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        return;
    }
    state->request = NULL;
    nx_request_settle(&request->base, state->terminal, state->transferred);
}

static nx_result_t cancel(void* context, nx_dac_tx_request_t* request) {
    nx_stm32f1_dac_dma_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->request == NULL || request != state->request)
        return NX_ERROR_STATE;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    begin_drain(state, NX_ERROR_CANCELLED, nx_time_now_us());
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}

static nx_time_us_t next_service(const void* context) {
    const nx_stm32f1_dac_dma_t* state = context;
    if (state->request == NULL ||
        nx_request_state(&state->request->base) == NX_REQUEST_QUARANTINED)
        return NX_DEADLINE_NEVER;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_time_us_t next = state->request->base.deadline;
    if (state->phase == DRAIN ||
        (state->phase == PLAYING && (state->dma_events & END_FLAGS) != 0U))
        next = nx_time_now_us();
    else if (state->phase == TAIL && state->check_at < next)
        next = state->check_at;
    nx_arch_irq_restore(saved);
    return next;
}

static nx_result_t info(const void* context, nx_dac_info_t* out) {
    const nx_stm32f1_dac_dma_t* state = context;
    if (state->config == NULL)
        return NX_ERROR_STATE;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_dac_info_t)))
        return NX_ERROR_INVALID;
    return nx_stm32f1_dac_timed_ops.info(&state->output, out);
}

static nx_result_t snapshot(const void* context, nx_dac_state_t* out) {
    const nx_stm32f1_dac_dma_t* state = context;
    if (state->config == NULL || dac_in_reset())
        return NX_ERROR_STATE;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_dac_state_t)))
        return NX_ERROR_INVALID;
    const nx_result_t result =
        nx_stm32f1_dac_timed_ops.state(&state->output, out);
    if (result == NX_SUCCESS) {
        out->running = state->request != NULL && state->phase != DRAIN;
        out->trigger_divisor =
            out->running ? (TIMER_PSC + 1U) * ((uint32_t)state->reload + 1U)
                         : 0U;
        out->faulted = state->terminal == NX_ERROR_IO;
    }
    return result;
}

static nx_result_t stop(void* context, nx_time_us_t deadline) {
    nx_stm32f1_dac_dma_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_ERROR_STATE;
    if (state->request != NULL) {
        (void)cancel(state, state->request);
        return NX_ERROR_BUSY;
    }
    const nx_result_t result =
        nx_stm32f1_dac_ops.stop(&state->output.dac, deadline);
    if (result == NX_SUCCESS)
        state->terminal = NX_SUCCESS;
    return result;
}

nx_result_t nx_stm32f1_dac_dma_close(nx_stm32f1_dac_dma_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (state->request != NULL)
        return NX_ERROR_BUSY;
    state->config = NULL;
    if (state->vector_owned) {
        if (!dma_clocked() || !lane_idle() || !vector_idle())
            return NX_ERROR_BUSY;
        NX_STM32F1_IRQ_SET_PRIORITY(DAC_IRQ, state->saved_priority);
        nx_arch_dsb();
        if (NX_STM32F1_IRQ_PRIORITY(DAC_IRQ) != state->saved_priority)
            return NX_ERROR_IO;
        state->vector_owned = false;
    }
    if (state->dma_gate_added) {
        if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA2EN, 0U))
            return NX_ERROR_IO;
        state->dma_gate_added = false;
    }
    const nx_result_t result = nx_stm32f1_dac_timed_close(&state->output);
    if (result == NX_SUCCESS)
        *state = (nx_stm32f1_dac_dma_t){0};
    return result;
}

const nx_dac_ops_t nx_stm32f1_dac_dma_ops = {
    .info = info, .stop = stop, .state = snapshot};
const nx_dac_tx_ops_t nx_stm32f1_dac_dma_tx_ops = {.submit = submit,
                                                   .cancel = cancel,
                                                   .service = service,
                                                   .next_service =
                                                       next_service};
