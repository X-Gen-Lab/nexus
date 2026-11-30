/**
 * \file            sequence.c
 * \brief           F103 advanced timer CH1 finite update DMA sequences.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "instance.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_tim.h"
#include "system/platform.h"
#include <stddef.h>
#include <string.h>

typedef struct {
    TIM_TypeDef* timer;
    DMA_TypeDef* dma;
    DMA_Channel_TypeDef* lane;
    GPIO_TypeDef* gpio;
    uint32_t timer_gate;
    uint32_t timer_reset;
    uint32_t dma_gate;
    uint32_t gpio_gate;
    uint32_t remap_mask;
    uint32_t dma_complete;
    uint32_t dma_half;
    uint32_t dma_error;
    IRQn_Type dma_irq;
    uint8_t pin;
} sequence_hardware_t;

#if defined(STM32F103xB)
_Static_assert(DMA1_Channel5_IRQn == 15, "F103RB TIM1 update DMA vector");
static const sequence_hardware_t hardware = {
    .timer = TIM1,
    .dma = DMA1,
    .lane = DMA1_Channel5,
    .gpio = GPIOA,
    .timer_gate = RCC_APB2ENR_TIM1EN,
    .timer_reset = RCC_APB2RSTR_TIM1RST,
    .dma_gate = RCC_AHBENR_DMA1EN,
    .gpio_gate = RCC_APB2ENR_IOPAEN,
    .remap_mask = AFIO_MAPR_TIM1_REMAP,
    .dma_complete = DMA_ISR_TCIF5,
    .dma_half = DMA_ISR_HTIF5,
    .dma_error = DMA_ISR_TEIF5,
    .dma_irq = DMA1_Channel5_IRQn,
    .pin = 8U,
};
#elif defined(STM32F103xE)
_Static_assert(DMA2_Channel1_IRQn == 56, "F103ZE TIM8 update DMA vector");
static const sequence_hardware_t hardware = {
    .timer = TIM8,
    .dma = DMA2,
    .lane = DMA2_Channel1,
    .gpio = GPIOC,
    .timer_gate = RCC_APB2ENR_TIM8EN,
    .timer_reset = RCC_APB2RSTR_TIM8RST,
    .dma_gate = RCC_AHBENR_DMA2EN,
    .gpio_gate = RCC_APB2ENR_IOPCEN,
    .dma_complete = DMA_ISR_TCIF1,
    .dma_half = DMA_ISR_HTIF1,
    .dma_error = DMA_ISR_TEIF1,
    .dma_irq = DMA2_Channel1_IRQn,
    .pin = 6U,
};
#else
#error "Timer sequence requires the reviewed F103xB or F103xE device"
#endif

_Static_assert(offsetof(TIM_TypeDef, ARR) == 0x2CU &&
                   offsetof(TIM_TypeDef, CCR4) == 0x40U &&
                   offsetof(TIM_TypeDef, DCR) == 0x48U &&
                   offsetof(TIM_TypeDef, DMAR) == 0x4CU,
               "TIM1/TIM8 native sequence register layout");

#define SEQUENCE_PAD_MASK  UINT32_C(0xF)
#define SEQUENCE_PAD_IDLE  UINT32_C(0x2)
#define SEQUENCE_PAD_AF    UINT32_C(0xA)
#define SEQUENCE_TICK_HZ   UINT32_C(1000000)
#define SEQUENCE_HCLK_HZ   UINT32_C(8000000)
#define SEQUENCE_PSC       (SEQUENCE_HCLK_HZ / SEQUENCE_TICK_HZ - 1U)
#define SEQUENCE_ITEMS     6U
#define SEQUENCE_ROW_BYTES (SEQUENCE_ITEMS * sizeof(uint16_t))
#define SEQUENCE_CR1       ((uint32_t)(TIM_CR1_URS | TIM_CR1_ARPE))
#define SEQUENCE_CCMR1     ((uint32_t)(LL_TIM_OCMODE_PWM1 | TIM_CCMR1_OC1PE))
#define SEQUENCE_DCR                                                           \
    ((uint32_t)(LL_TIM_DMABURST_BASEADDR_ARR |                                 \
                LL_TIM_DMABURST_LENGTH_6TRANSFERS))
#define DMA_SOURCES                                                            \
    ((uint32_t)(DMA_CCR_EN | DMA_CCR_TCIE | DMA_CCR_TEIE | DMA_CCR_HTIE))
#define DMA_PROFILE                                                            \
    ((uint32_t)(DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_PSIZE_0 |                 \
                DMA_CCR_MSIZE_0 | DMA_CCR_PL_1 | DMA_CCR_TCIE | DMA_CCR_TEIE))
#define DMA_STOP_POLLS 16U

enum sequence_effect {
    SEQUENCE_AFIO = 1U,
    SEQUENCE_DMA_GATE = 2U,
    SEQUENCE_TIMER = 4U,
    SEQUENCE_PRIORITY = 8U,
    SEQUENCE_READY = 16U,
    SEQUENCE_RESET = 32U,
    SEQUENCE_CLOSING = 64U
};

enum sequence_tail {
    SEQUENCE_WAIT_DMA,
    SEQUENCE_WAIT_SHADOW,
    SEQUENCE_WAIT_PERIOD,
    SEQUENCE_TAIL_DONE
};

static bool ready(const nx_stm32f1_timer_sequence_t* state) {
    return state != NULL && (state->effects & SEQUENCE_READY) != 0U;
}

static bool clock_ready(void) {
    return nx_stm32f1_system_live() &&
           (RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE2)) ==
               RCC_CFGR_SWS_HSI;
}

static bool timer_clocked(void) {
    return (RCC->APB2ENR & hardware.timer_gate) != 0U;
}

static bool dma_clocked(void) {
    return (RCC->AHBENR & hardware.dma_gate) != 0U;
}

static uint32_t dma_events(void) {
    return hardware.dma_complete | hardware.dma_half | hardware.dma_error;
}

static bool vector_idle(void) {
    return NVIC_GetEnableIRQ(hardware.dma_irq) == 0U &&
           NVIC_GetPendingIRQ(hardware.dma_irq) == 0U &&
           NVIC_GetActive(hardware.dma_irq) == 0U;
}

static bool lane_idle(void) {
    return hardware.lane->CCR == 0U && hardware.lane->CPAR == 0U &&
           hardware.lane->CMAR == 0U && hardware.lane->CNDTR == 0U &&
           (hardware.dma->ISR & dma_events()) == 0U && vector_idle();
}

static bool write_register(volatile uint32_t* reg, uint32_t value) {
    NX_STM32F1_WRITE(reg, value);
    nx_arch_dsb();
    return *reg == value;
}

static bool clear_update(void) {
    NX_STM32F1_WRITE(&hardware.timer->SR, ~(uint32_t)TIM_SR_UIF);
    nx_arch_dsb();
    return (hardware.timer->SR & TIM_SR_UIF) == 0U;
}

static bool release_reset(nx_stm32f1_timer_sequence_t* state) {
    if (!nx_stm32f1_write_masked(&RCC->APB2RSTR, hardware.timer_reset, 0U))
        return false;
    state->effects &= (uint8_t)~SEQUENCE_RESET;
    return true;
}

static bool reset_timer(nx_stm32f1_timer_sequence_t* state) {
    state->effects |= SEQUENCE_RESET;
    return nx_stm32f1_write_masked(&RCC->APB2RSTR, hardware.timer_reset,
                                   hardware.timer_reset) &&
           release_reset(state);
}

/** \brief Reseed the inactive shadow and discard any interrupted DMAR index. */
static bool seed_idle(nx_stm32f1_timer_sequence_t* state, uint32_t period) {
    if (!reset_timer(state))
        return false;
    LL_TIM_SetPrescaler(hardware.timer, SEQUENCE_PSC);
    LL_TIM_SetAutoReload(hardware.timer, period - 1U);
    LL_TIM_OC_SetCompareCH1(hardware.timer, 0U);
    if (!write_register(&hardware.timer->CR1, SEQUENCE_CR1) ||
        !write_register(&hardware.timer->CCMR1, SEQUENCE_CCMR1) ||
        hardware.timer->DIER != 0U)
        return false;
    /* URS and UDE off keep software shadow seeding away from the DMA lane. */
    LL_TIM_GenerateEvent_UPDATE(hardware.timer);
    NX_STM32F1_WRITE(&hardware.timer->SR, 0U);
    nx_arch_dsb();
    return hardware.timer->PSC == SEQUENCE_PSC &&
           hardware.timer->ARR == period - 1U && hardware.timer->CNT == 0U &&
           hardware.timer->RCR == 0U && hardware.timer->CCR1 == 0U &&
           hardware.timer->CCER == 0U && hardware.timer->DCR == 0U &&
           hardware.timer->SR == 0U && hardware.timer->BDTR == 0U &&
           hardware.timer->SMCR == 0U;
}

static uint16_t pad_bit(void) {
    return (uint16_t)(UINT32_C(1) << hardware.pin);
}

static uint32_t pad_field(uint32_t mode) {
    return mode << (4U * (hardware.pin % 8U));
}

static volatile uint32_t* pad_register(void) {
    return hardware.pin < 8U ? &hardware.gpio->CRL : &hardware.gpio->CRH;
}

static bool pad_mode(uint32_t mode) {
    return (RCC->APB2ENR & hardware.gpio_gate) != 0U &&
           (hardware.gpio->ODR & pad_bit()) == 0U &&
           nx_stm32f1_write_masked(pad_register(), pad_field(SEQUENCE_PAD_MASK),
                                   pad_field(mode));
}

static bool hardware_idle(void) {
    return clock_ready() && timer_clocked() && dma_clocked() &&
           (RCC->APB2RSTR & hardware.timer_reset) == 0U && lane_idle() &&
           hardware.timer->DIER == 0U && hardware.timer->CR1 == SEQUENCE_CR1 &&
           hardware.timer->CCER == 0U && hardware.timer->BDTR == 0U &&
           hardware.timer->DCR == 0U &&
           (RCC->APB2ENR & hardware.gpio_gate) != 0U &&
           (hardware.gpio->ODR & pad_bit()) == 0U &&
           (*pad_register() & pad_field(SEQUENCE_PAD_MASK)) ==
               pad_field(SEQUENCE_PAD_IDLE);
}

/** \brief Park the pin before disabling and freezing a potentially high OC1. */
static bool quiet_output(void) {
    const bool parked = pad_mode(SEQUENCE_PAD_IDLE);
    if (!timer_clocked())
        return false;
    const bool withdrawn = write_register(&hardware.timer->BDTR, 0U);
    const bool disabled = write_register(&hardware.timer->CCER, 0U);
    const bool stopped = write_register(&hardware.timer->CR1, SEQUENCE_CR1);
    return parked && withdrawn && disabled && stopped;
}

void nx_stm32f1_timer_sequence_dma_irq(nx_stm32f1_timer_sequence_t* state) {
    if (state == NULL || state->active == NULL || !dma_clocked())
        return;
    const uint32_t events = hardware.dma->ISR & dma_events();
    if (events != 0U) {
        state->events |= events;
        /* ES096 and ES0340 require individual flag clears during TE. */
        NX_STM32F1_WRITE(&hardware.dma->IFCR, events);
        nx_arch_dsb();
    }
}

/** \brief Confirm the engine stopped before clearing its vector and flags. */
static bool detach_dma(nx_stm32f1_timer_sequence_t* state) {
    NVIC_DisableIRQ(hardware.dma_irq);
    if (!dma_clocked())
        return false;
    NX_STM32F1_WRITE(&hardware.lane->CCR, hardware.lane->CCR & ~DMA_SOURCES);
    nx_arch_dsb();
    for (unsigned i = 0U; i < DMA_STOP_POLLS; ++i) {
        if ((hardware.lane->CCR & DMA_SOURCES) == 0U) {
            nx_stm32f1_timer_sequence_dma_irq(state);
            NVIC_ClearPendingIRQ(hardware.dma_irq);
            nx_arch_dsb();
            return vector_idle() && (hardware.dma->ISR & dma_events()) == 0U;
        }
    }
    return false;
}

static bool clear_addresses(void) {
    return write_register(&hardware.lane->CCR, 0U) &&
           write_register(&hardware.lane->CPAR, 0U) &&
           write_register(&hardware.lane->CMAR, 0U) &&
           write_register(&hardware.lane->CNDTR, 0U);
}

/** \brief Private controls and device aliases are outside caller storage. */
static bool independent_span(const nx_stm32f1_timer_sequence_t* state,
                             const void* data, size_t bytes, size_t alignment) {
    return nx_io_dispatch_span(data, bytes, alignment) &&
           !nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(data, bytes, state->regions,
                                   state->region_count *
                                       sizeof(*state->regions)) &&
           !nx_io_dispatch_overlap(data, bytes,
                                   (const void*)UINT32_C(0x22000000),
                                   UINT32_C(0x02000000)) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)SCS_BASE,
                                   UINT32_C(0x1000));
}

/** \brief The loan chain and all stream payload ranges have been validated. */
static bool overlaps_loan(const nx_frame_dma_loan_t* loan, const void* data,
                          size_t bytes) {
    const nx_frame_stream_t* frame = loan->owner;
    const nx_stream_t* stream = frame->stream;
    if (nx_io_dispatch_overlap(data, bytes, loan, sizeof(*loan)) ||
        nx_io_dispatch_overlap(data, bytes, frame, sizeof(*frame)) ||
        nx_io_dispatch_overlap(data, bytes, stream, sizeof(*stream)) ||
        nx_io_dispatch_overlap(data, bytes, stream->slots,
                               stream->count * sizeof(*stream->slots)))
        return true;
    for (size_t i = 0U; i < stream->count; ++i)
        if (nx_io_dispatch_overlap(data, bytes, stream->slots[i].data,
                                   stream->slots[i].capacity))
            return true;
    return false;
}

static nx_result_t validate_frame(const nx_stm32f1_timer_sequence_t* state,
                                  const nx_timer_sequence_request_t* request,
                                  nx_frame_dma_view_t* view) {
    const nx_frame_dma_loan_t* loan = request->source;
    if (!independent_span(state, loan, sizeof(*loan),
                          _Alignof(nx_frame_dma_loan_t)) ||
        !independent_span(state, loan->owner, sizeof(*loan->owner),
                          _Alignof(nx_frame_stream_t)) ||
        !independent_span(state, loan->owner->stream,
                          sizeof(*loan->owner->stream),
                          _Alignof(nx_stream_t)) ||
        loan->owner->layout.plane_count != 1U)
        return NX_ERROR_INVALID;
    const nx_stream_t* stream = loan->owner->stream;
    if (stream->count == 0U ||
        stream->count > SIZE_MAX / sizeof(*stream->slots) ||
        !independent_span(state, stream->slots,
                          stream->count * sizeof(*stream->slots),
                          _Alignof(nx_stream_slot_t)))
        return NX_ERROR_INVALID;
    for (size_t i = 0U; i < stream->count; ++i)
        if (!independent_span(state, stream->slots[i].data,
                              stream->slots[i].capacity, 1U))
            return NX_ERROR_INVALID;
    if (overlaps_loan(loan, request, sizeof(*request)))
        return NX_ERROR_INVALID;
    const nx_frame_plane_t* plane = &loan->owner->layout.planes[0];
    if (plane->offset != 0U || plane->row_bytes != SEQUENCE_ROW_BYTES ||
        plane->stride != SEQUENCE_ROW_BYTES || plane->rows == 0U ||
        plane->rows > UINT16_MAX / SEQUENCE_ITEMS ||
        loan->block.length != plane->rows * SEQUENCE_ROW_BYTES)
        return NX_ERROR_INVALID;
    nx_result_t result = nx_frame_dma_view(loan, 0U, 0U, 0U, SEQUENCE_ROW_BYTES,
                                           plane->rows, view);
    if (result != NX_SUCCESS)
        return result;
    result = nx_dma_buffer_validate(state->regions, state->region_count,
                                    view->data, view->span_bytes,
                                    _Alignof(uint16_t), NX_DMA_TO_DEVICE);
    if (result != NX_SUCCESS)
        return result;

    /* Each immutable row must be a complete timer burst. DMA keeps its source.
     */
    for (size_t row = 0U; row < view->rows; ++row) {
        uint16_t items[SEQUENCE_ITEMS];
        memcpy(items, view->data + row * view->stride, sizeof(items));
        const uint32_t period = (uint32_t)items[0] + 1U;
        if (period < state->period || items[2] > period ||
            (items[1] | items[3] | items[4] | items[5]) != 0U)
            return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}

static bool arm(const nx_frame_dma_view_t* view, uint16_t items) {
    LL_TIM_ConfigDMABurst(hardware.timer, LL_TIM_DMABURST_BASEADDR_ARR,
                          LL_TIM_DMABURST_LENGTH_6TRANSFERS);
    if (hardware.timer->DCR != SEQUENCE_DCR ||
        !write_register(&hardware.lane->CPAR,
                        (uint32_t)(uintptr_t)&hardware.timer->DMAR) ||
        !write_register(&hardware.lane->CMAR,
                        (uint32_t)(uintptr_t)view->data) ||
        !write_register(&hardware.lane->CNDTR, items) ||
        !write_register(&hardware.lane->CCR, DMA_PROFILE))
        return false;
    NVIC_EnableIRQ(hardware.dma_irq);
    return NVIC_GetEnableIRQ(hardware.dma_irq) != 0U &&
           write_register(&hardware.lane->CCR, DMA_PROFILE | DMA_CCR_EN) &&
           write_register(&hardware.timer->CCER, TIM_CCER_CC1E) &&
           write_register(&hardware.timer->BDTR, TIM_BDTR_MOE) &&
           pad_mode(SEQUENCE_PAD_AF) &&
           write_register(&hardware.timer->DIER, TIM_DIER_UDE) &&
           write_register(&hardware.timer->CR1, SEQUENCE_CR1 | TIM_CR1_CEN);
}

static nx_result_t submit(void* context, nx_timer_sequence_request_t* request) {
    nx_stm32f1_timer_sequence_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!ready(state) || (state->effects & SEQUENCE_CLOSING) != 0U)
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    if (!independent_span(state, request, sizeof(*request),
                          _Alignof(nx_timer_sequence_request_t)))
        return NX_ERROR_INVALID;
    if (!hardware_idle())
        return NX_ERROR_STATE;
    if (nx_request_state(&request->base) != NX_REQUEST_READY)
        return NX_ERROR_STATE;

    nx_frame_dma_view_t view;
    nx_result_t result = validate_frame(state, request, &view);
    if (result != NX_SUCCESS)
        return result;
    const nx_time_us_t now = nx_time_now_us();
    if (nx_deadline_expired(request->base.deadline, now))
        return NX_ERROR_TIMEOUT;
    result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS)
        return result;

    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    state->active = request;
    state->observed_at = now;
    state->items = (uint16_t)(view.rows * SEQUENCE_ITEMS);
    state->tail = SEQUENCE_WAIT_DMA;
    state->events = 0U;
    state->result = arm(&view, state->items) ? NX_SUCCESS : NX_ERROR_IO;
    if (state->result != NX_SUCCESS)
        (void)quiet_output();
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}

static nx_result_t quarantine(nx_stm32f1_timer_sequence_t* state,
                              nx_result_t error) {
    (void)nx_request_transition(&state->active->base, NX_REQUEST_QUARANTINED);
    return error;
}

static nx_result_t drain(nx_stm32f1_timer_sequence_t* state) {
    nx_timer_sequence_request_t* request = state->active;
    if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE)
        (void)nx_request_transition(&request->base, NX_REQUEST_DRAINING);
    /* A failed release leaves the timer in reset and unable to acknowledge
     * MMIO. */
    if ((state->effects & SEQUENCE_RESET) != 0U && !release_reset(state))
        return quarantine(state, NX_ERROR_BUSY);
    const bool requests_off =
        timer_clocked() && write_register(&hardware.timer->DIER, 0U);
    if (state->result != NX_SUCCESS || !requests_off)
        (void)quiet_output();
    const bool detached = detach_dma(state);
    if (state->history_lost)
        return quarantine(state, NX_ERROR_STATE);
    if (!requests_off || !detached) {
        if (state->result == NX_SUCCESS) {
            state->result = NX_ERROR_IO;
            (void)quiet_output();
        }
        return quarantine(state, NX_ERROR_BUSY);
    }

    const uint32_t remaining = hardware.lane->CNDTR;
    if (remaining > state->items) {
        (void)quiet_output();
        return quarantine(state, NX_ERROR_STATE);
    }
    if (state->result == NX_SUCCESS &&
        ((state->events & hardware.dma_error) != 0U || remaining != 0U))
        state->result = NX_ERROR_IO;
    if (state->result == NX_SUCCESS && state->tail < SEQUENCE_TAIL_DONE) {
        if (hardware.timer->CR1 != (SEQUENCE_CR1 | TIM_CR1_CEN) ||
            hardware.timer->CCER != TIM_CCER_CC1E ||
            hardware.timer->BDTR != TIM_BDTR_MOE) {
            state->result = NX_ERROR_IO;
        } else {
            /* Discard the stale UIF, then observe final shadow application
             * and an entire period in two separate clear-and-read phases. */
            if (state->tail != SEQUENCE_WAIT_DMA &&
                (hardware.timer->SR & TIM_SR_UIF) == 0U)
                return NX_ERROR_BUSY;
            if (!clear_update())
                return quarantine(state, NX_ERROR_BUSY);
            if (++state->tail != SEQUENCE_TAIL_DONE)
                return NX_ERROR_BUSY;
        }
    }

    if (!quiet_output() || !clear_addresses() ||
        !write_register(&hardware.timer->DCR, 0U) ||
        !seed_idle(state, state->period))
        return quarantine(state, NX_ERROR_BUSY);
    if (state->result == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, nx_time_now_us()))
        state->result = NX_ERROR_TIMEOUT;
    const nx_dma_drain_facts_t facts = {state->items, remaining, true, true,
                                        true};
    const nx_result_t released =
        nx_frame_dma_release(request->source->owner, request->source, &facts);
    if (released != NX_SUCCESS)
        return quarantine(state, released);
    const nx_result_t result = state->result;
    const size_t bytes =
        result == NX_SUCCESS ? state->items * sizeof(uint16_t) : 0U;
    state->active = NULL;
    state->events = 0U;
    nx_request_settle(&request->base, result, bytes);
    return result;
}

static nx_result_t service(void* context) {
    nx_stm32f1_timer_sequence_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!ready(state))
        return NX_ERROR_STATE;
    if (state->active == NULL)
        return NX_SUCCESS;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    if (!clock_ready() || !timer_clocked() || !dma_clocked() ||
        ((state->effects & SEQUENCE_RESET) == 0U &&
         (RCC->APB2RSTR & hardware.timer_reset) != 0U) ||
        now < state->observed_at) {
        state->history_lost = true;
        state->result = NX_ERROR_STATE;
    }
    state->observed_at = now;
    nx_stm32f1_timer_sequence_dma_irq(state);
    if (state->result == NX_SUCCESS) {
        if ((state->events & hardware.dma_error) != 0U)
            state->result = NX_ERROR_IO;
        else if (nx_deadline_expired(state->active->base.deadline, now))
            state->result = NX_ERROR_TIMEOUT;
    }
    const nx_result_t result =
        state->result != NX_SUCCESS ||
                (state->events & hardware.dma_complete) != 0U
            ? drain(state)
            : NX_ERROR_BUSY;
    nx_arch_irq_restore(saved);
    return result;
}

static nx_result_t cancel(void* context, nx_timer_sequence_request_t* request) {
    nx_stm32f1_timer_sequence_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!ready(state) || request == NULL || state->active != request)
        return NX_ERROR_STATE;
    if (state->result == NX_SUCCESS)
        state->result = NX_ERROR_CANCELLED;
    return service(state);
}

static nx_result_t stop(void* context) {
    nx_stm32f1_timer_sequence_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!ready(state))
        return NX_ERROR_STATE;
    if (state->active != NULL) {
        const nx_result_t result = cancel(state, state->active);
        if (state->active != NULL)
            return result;
    }
    return hardware_idle() ? NX_SUCCESS : NX_ERROR_STATE;
}

static nx_result_t observe(const void* context,
                           nx_timer_sequence_state_t* out) {
    const nx_stm32f1_timer_sequence_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!ready(state) || !clock_ready() || !timer_clocked())
        return NX_ERROR_STATE;
    const nx_timer_sequence_request_t* request = state->active;
    if (!independent_span(state, out, sizeof(*out),
                          _Alignof(nx_timer_sequence_state_t)) ||
        (request != NULL &&
         (nx_io_dispatch_overlap(out, sizeof(*out), request,
                                 sizeof(*request)) ||
          overlaps_loan(request->source, out, sizeof(*out)))))
        return NX_ERROR_INVALID;
    *out = (nx_timer_sequence_state_t){
        .layout = NX_TIMER_SEQUENCE_ARR_RCR_CCR1_CCR4,
        .tick_hz = SEQUENCE_TICK_HZ,
        .min_period_ticks = state->period,
        .hclk_hz = SEQUENCE_HCLK_HZ,
        .burst_budget_hclk_cycles = state->budget,
        .items_per_frame = SEQUENCE_ITEMS,
        .max_dma_items = UINT16_MAX,
        .native_bits = 16U,
        .channel_mask = 1U,
        .running = (hardware.timer->CR1 & TIM_CR1_CEN) != 0U,
        .fault = state->result == NX_ERROR_IO || state->history_lost,
        .quarantined = request != NULL && nx_request_state(&request->base) ==
                                              NX_REQUEST_QUARANTINED};
    return NX_SUCCESS;
}

static nx_result_t encode(const void* context,
                          const nx_timer_sequence_step_t* steps, size_t count,
                          void* storage, size_t capacity, size_t* bytes) {
    const nx_stm32f1_timer_sequence_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!ready(state) || (state->effects & SEQUENCE_CLOSING) != 0U)
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    if (count == 0U || count > SIZE_MAX / sizeof(*steps))
        return NX_ERROR_INVALID;
    if (count > UINT16_MAX / SEQUENCE_ITEMS)
        return NX_ERROR_UNSUPPORTED;
    const size_t descriptors = count * sizeof(*steps);
    const size_t encoded = count * SEQUENCE_ROW_BYTES;
    if (!independent_span(state, steps, descriptors,
                          _Alignof(nx_timer_sequence_step_t)) ||
        !independent_span(state, storage, capacity, _Alignof(uint16_t)) ||
        !independent_span(state, bytes, sizeof(*bytes), _Alignof(size_t)) ||
        nx_io_dispatch_overlap(storage, capacity, steps, descriptors) ||
        nx_io_dispatch_overlap(bytes, sizeof(*bytes), steps, descriptors) ||
        nx_io_dispatch_overlap(bytes, sizeof(*bytes), storage, capacity))
        return NX_ERROR_INVALID;
    if (capacity < encoded)
        return NX_ERROR_OVERFLOW;
    for (size_t row = 0U; row < count; ++row) {
        const nx_timer_sequence_step_t* step = &steps[row];
        const uint32_t period = step->period_ticks;
        if (period == 0U)
            return NX_ERROR_INVALID;
        if (period < state->period || period > UINT16_MAX + UINT32_C(1) ||
            step->channel_count != 1U)
            return NX_ERROR_UNSUPPORTED;
        const uint32_t* duty = step->duty_ticks;
        if (!independent_span(state, duty, sizeof(*duty), _Alignof(uint32_t)) ||
            nx_io_dispatch_overlap(duty, sizeof(*duty), steps, descriptors) ||
            nx_io_dispatch_overlap(duty, sizeof(*duty), storage, capacity) ||
            nx_io_dispatch_overlap(duty, sizeof(*duty), bytes,
                                   sizeof(*bytes)) ||
            *duty > period)
            return NX_ERROR_INVALID;
        if (*duty > UINT16_MAX)
            return NX_ERROR_UNSUPPORTED;
    }
    for (size_t row = 0U; row < count; ++row) {
        const uint16_t native[SEQUENCE_ITEMS] = {
            (uint16_t)(steps[row].period_ticks - 1U),
            0U,
            (uint16_t)*steps[row].duty_ticks,
            0U,
            0U,
            0U};
        memcpy((uint8_t*)storage + row * SEQUENCE_ROW_BYTES, native,
               sizeof(native));
    }
    *bytes = encoded;
    return NX_SUCCESS;
}

static bool release_afio(nx_stm32f1_timer_sequence_t* state) {
    if (hardware.remap_mask != 0U && (state->effects & SEQUENCE_AFIO) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN, 0U))
            return false;
        state->effects &= (uint8_t)~SEQUENCE_AFIO;
    }
    return true;
}

nx_result_t nx_stm32f1_timer_sequence_prepare(
    nx_stm32f1_timer_sequence_t* state, const nx_dma_memory_region_t* regions,
    size_t region_count, uint32_t period, uint32_t budget, uint32_t priority) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || regions == NULL || region_count == 0U ||
        region_count > 16U || period < 2U ||
        period > UINT16_MAX + UINT32_C(1) || budget == 0U ||
        budget >= period * (SEQUENCE_PSC + 1U) ||
        priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (!clock_ready())
        return NX_ERROR_UNSUPPORTED;
    if (state->effects != 0U || state->pads.registers != NULL ||
        timer_clocked() || (RCC->APB2RSTR & hardware.timer_reset) != 0U ||
        !vector_idle())
        return NX_ERROR_BUSY;
    if (hardware.remap_mask != 0U) {
        if ((RCC->APB2ENR & RCC_APB2ENR_AFIOEN) == 0U) {
            state->effects |= SEQUENCE_AFIO;
            if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN,
                                         RCC_APB2ENR_AFIOEN))
                return NX_ERROR_IO;
        }
        const bool remapped = (AFIO->MAPR & hardware.remap_mask) != 0U;
        if (!release_afio(state))
            return NX_ERROR_IO;
        if (remapped)
            return NX_ERROR_UNSUPPORTED;
    }
    if (!dma_clocked()) {
        state->effects |= SEQUENCE_DMA_GATE;
        if (!nx_stm32f1_write_masked(&RCC->AHBENR, hardware.dma_gate,
                                     hardware.dma_gate))
            return NX_ERROR_IO;
    }
    if (!lane_idle())
        return NX_ERROR_BUSY;

    nx_result_t result =
        nx_stm32f1_pads_capture(&state->pads, hardware.gpio, pad_bit());
    if (result == NX_SUCCESS) {
        const uint32_t idle = pad_field(SEQUENCE_PAD_IDLE);
        result =
            nx_stm32f1_pads_apply(&state->pads, hardware.pin < 8U ? idle : 0U,
                                  hardware.pin >= 8U ? idle : 0U, 0U);
    }
    if (result != NX_SUCCESS)
        return result;
    state->effects |= SEQUENCE_TIMER;
    if (!nx_stm32f1_write_masked(&RCC->APB2ENR, hardware.timer_gate,
                                 hardware.timer_gate) ||
        !seed_idle(state, period))
        return NX_ERROR_IO;

    state->saved_priority = (uint8_t)NVIC_GetPriority(hardware.dma_irq);
    state->effects |= SEQUENCE_PRIORITY;
    NVIC_SetPriority(hardware.dma_irq, priority);
    if (NVIC_GetPriority(hardware.dma_irq) != priority)
        return NX_ERROR_IO;
    state->regions = regions;
    state->region_count = region_count;
    state->period = period;
    state->budget = budget;
    state->effects |= SEQUENCE_READY;
    return NX_SUCCESS;
}

nx_result_t
nx_stm32f1_timer_sequence_close(nx_stm32f1_timer_sequence_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (ready(state)) {
        state->effects |= SEQUENCE_CLOSING;
        const nx_result_t result = stop(state);
        if (result != NX_SUCCESS)
            return result;
        state->effects &= (uint8_t)~SEQUENCE_READY;
    }
    if ((state->effects & SEQUENCE_PRIORITY) != 0U) {
        if (!vector_idle())
            return NX_ERROR_BUSY;
        NVIC_SetPriority(hardware.dma_irq, state->saved_priority);
        if (NVIC_GetPriority(hardware.dma_irq) != state->saved_priority)
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~SEQUENCE_PRIORITY;
    }
    if ((state->effects & SEQUENCE_TIMER) != 0U) {
        if (((timer_clocked() || (state->effects & SEQUENCE_RESET) != 0U) &&
             !reset_timer(state)) ||
            !nx_stm32f1_write_masked(&RCC->APB2ENR, hardware.timer_gate, 0U))
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~SEQUENCE_TIMER;
    }
    nx_result_t result = nx_stm32f1_pads_restore(&state->pads);
    if (result != NX_SUCCESS)
        return result;
    if ((state->effects & SEQUENCE_DMA_GATE) != 0U &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, hardware.dma_gate, 0U))
        return NX_ERROR_IO;
    state->effects &= (uint8_t)~SEQUENCE_DMA_GATE;
    if (!release_afio(state))
        return NX_ERROR_IO;
    *state = (nx_stm32f1_timer_sequence_t){0};
    return NX_SUCCESS;
}

const nx_timer_sequence_ops_t nx_stm32f1_timer_sequence_ops = {
    .submit = submit,
    .cancel = cancel,
    .service = service,
    .stop = stop,
    .state = observe,
    .encode = encode,
};
