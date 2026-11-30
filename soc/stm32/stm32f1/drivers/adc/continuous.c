/**
 * \file            continuous.c
 * \brief           STM32F103RB timer-triggered ADC1 circular DMA blocks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/adc/continuous.h"
#include "dispatch_checks.h"
#include "drivers/adc/regular_calibration.h"
#include "system/platform.h"
#include <string.h>

#ifndef STM32F103xB
#error "ADC circular DMA requires the reviewed F103xB controller layout"
#endif

#ifndef NX_STM32F1_ADC_NVIC
#define NX_STM32F1_ADC_NVIC(name) NVIC_##name
#endif

#define ADC_IDLE (LL_ADC_REG_TRIG_SOFTWARE | ADC_CR2_ADON)
#define ADC_ARMED                                                              \
    (LL_ADC_REG_TRIG_EXT_TIM3_TRGO | ADC_CR2_ADON | ADC_CR2_EXTTRIG |          \
     ADC_CR2_DMA)
#define DMA_FLAGS (DMA_ISR_HTIF1 | DMA_ISR_TCIF1 | DMA_ISR_TEIF1)
#define DMA_CLEAR (DMA_IFCR_CHTIF1 | DMA_IFCR_CTCIF1 | DMA_IFCR_CTEIF1)
#define DMA_MODE                                                               \
    (DMA_CCR_CIRC | DMA_CCR_MINC | DMA_CCR_PSIZE_0 | DMA_CCR_MSIZE_0 |         \
     DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_TEIE)
#define DMA_IRQ DMA1_Channel1_IRQn

enum {
    TIMER_GATE = 1U,
    DMA_GATE = 2U,
    IRQ_OWNED = 4U,
    READY = 8U,
    ACTIVE = 16U,
    TIMER_DIRTY = 32U,
    STOPPING = 64U,
    TIMER_HZ = 1000000U,
    ADC_HZ = 4000000U,
    MAX_SCAN_HZ = 10000U,
    BLOCK_BYTES = NX_STM32F1_ADC_HALF * sizeof(uint16_t)
};

static bool irq_idle(IRQn_Type irq) {
    return !NX_STM32F1_ADC_NVIC(GetEnableIRQ)(irq) &&
           !NX_STM32F1_ADC_NVIC(GetPendingIRQ)(irq) &&
           !NX_STM32F1_ADC_NVIC(GetActive)(irq);
}

static bool timer_idle(void) {
    return TIM3->CR1 == 0U && TIM3->CR2 == 0U && TIM3->DIER == 0U &&
           TIM3->SMCR == 0U && TIM3->CCER == 0U && TIM3->CCMR1 == 0U &&
           TIM3->CCMR2 == 0U && TIM3->SR == 0U && TIM3->CNT == 0U &&
           TIM3->PSC == 0U && TIM3->ARR == UINT16_MAX;
}

static bool lane_idle(void) {
    return DMA1_Channel1->CCR == 0U && DMA1_Channel1->CMAR == 0U &&
           DMA1_Channel1->CPAR == 0U && DMA1_Channel1->CNDTR == 0U &&
           (DMA1->ISR & DMA_FLAGS) == 0U;
}

static bool clocks_live(void) {
    const uint32_t mask = RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1 |
                          RCC_CFGR_PPRE2 | RCC_CFGR_ADCPRE;
    return (RCC->CFGR & mask) == RCC_CFGR_SWS_HSI &&
           (RCC->APB1ENR & RCC_APB1ENR_TIM3EN) != 0U &&
           (RCC->APB2ENR & RCC_APB2ENR_ADC1EN) != 0U &&
           (RCC->AHBENR & RCC_AHBENR_DMA1EN) != 0U;
}

nx_result_t nx_stm32f1_adc_continuous_prepare(
    nx_stm32f1_adc_continuous_t* state, uint32_t apb2_hz, uint32_t reference_mv,
    uint32_t first, uint32_t second, const nx_dma_memory_region_t* regions,
    size_t region_count, uint32_t priority) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || priority >= (1U << __NVIC_PRIO_BITS) ||
        region_count == 0U || region_count > 16U)
        return NX_ERROR_INVALID;
    nx_result_t result = nx_dma_buffer_validate(
        regions, region_count, (const void*)(uintptr_t)&state->stage,
        sizeof(state->stage), _Alignof(uint16_t), NX_DMA_FROM_DEVICE);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if (state->effects != 0U || state->adc.effects != 0U ||
        (RCC->APB1ENR & RCC_APB1ENR_TIM3EN) != 0U ||
        (RCC->APB1RSTR & RCC_APB1RSTR_TIM3RST) != 0U || !irq_idle(TIM3_IRQn) ||
        !irq_idle(DMA_IRQ))
        return NX_ERROR_BUSY;

    state->effects = TIMER_GATE;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM3EN,
                                 RCC_APB1ENR_TIM3EN))
        return NX_ERROR_IO;
    if (!timer_idle())
        return NX_ERROR_BUSY;
    if ((RCC->AHBENR & RCC_AHBENR_DMA1EN) == 0U) {
        state->effects |= DMA_GATE;
        if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA1EN,
                                     RCC_AHBENR_DMA1EN))
            return NX_ERROR_IO;
    }
    if (!lane_idle())
        return NX_ERROR_BUSY;

    result = nx_stm32f1_adc_prepare_scan(&state->adc, apb2_hz, reference_mv,
                                         first, second, &state->scan_ticks);
    if (result != NX_SUCCESS)
        return result;
    state->priority = (uint8_t)priority;
    state->previous_priority =
        (uint8_t)NX_STM32F1_ADC_NVIC(GetPriority)(DMA_IRQ);
    state->effects |= IRQ_OWNED;
    NX_STM32F1_ADC_NVIC(SetPriority)(DMA_IRQ, priority);
    if (NX_STM32F1_ADC_NVIC(GetPriority)(DMA_IRQ) != priority)
        return NX_ERROR_IO;
    state->effects |= READY;
    return NX_SUCCESS;
}

/** \brief Withdraw the trigger, converter and memory before returning storage.
 */
static bool detach(nx_stm32f1_adc_continuous_t* state) {
    NX_STM32F1_ADC_NVIC(DisableIRQ)(DMA_IRQ);
    if (NX_STM32F1_ADC_NVIC(GetEnableIRQ)(DMA_IRQ) || !clocks_live() ||
        !nx_stm32f1_write_masked(&TIM3->CR1, TIM_CR1_CEN, 0U) ||
        !nx_stm32f1_adc_power_down(ADC1) ||
        !nx_stm32f1_write_masked(&DMA1_Channel1->CCR, DMA_CCR_EN, 0U))
        return false;

    /* ES096 2.4.1 requires individual channel flags, never CGIF1. */
    NX_STM32F1_WRITE(&DMA1->IFCR, DMA_CLEAR);
    NX_STM32F1_WRITE(&DMA1_Channel1->CCR, 0U);
    NX_STM32F1_WRITE(&DMA1_Channel1->CNDTR, 0U);
    NX_STM32F1_WRITE(&DMA1_Channel1->CPAR, 0U);
    NX_STM32F1_WRITE(&DMA1_Channel1->CMAR, 0U);
    nx_arch_dsb();
    NX_STM32F1_ADC_NVIC(ClearPendingIRQ)(DMA_IRQ);
    if (!lane_idle() || NX_STM32F1_ADC_NVIC(GetPendingIRQ)(DMA_IRQ))
        return false;
    state->effects &= (uint8_t)~ACTIVE;
    return true;
}

static bool independent(const nx_stm32f1_adc_continuous_t* state,
                        const void* pointer, size_t bytes, size_t alignment) {
    return nx_io_dispatch_span(pointer, bytes, alignment) &&
           !nx_io_dispatch_overlap(pointer, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(pointer, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(pointer, bytes,
                                   &nx_stm32f1_adc_continuous_ops,
                                   sizeof(nx_stm32f1_adc_continuous_ops));
}

static nx_result_t validate_stream(const nx_stm32f1_adc_continuous_t* state,
                                   const nx_stream_t* stream) {
    if (!independent(state, stream, sizeof(*stream), _Alignof(nx_stream_t)) ||
        stream->count < 2U || stream->count > SIZE_MAX / sizeof(*stream->slots))
        return NX_ERROR_INVALID;
    const size_t metadata = stream->count * sizeof(*stream->slots);
    if (!independent(state, stream->slots, metadata,
                     _Alignof(nx_stream_slot_t)) ||
        nx_io_dispatch_overlap(stream, sizeof(*stream), stream->slots,
                               metadata))
        return NX_ERROR_INVALID;
    if (stream->outstanding != 0U || stream->stopping ||
        stream->producer >= stream->count ||
        stream->consumer != stream->producer)
        return NX_ERROR_BUSY;
    if (stream->epoch == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    for (size_t i = 0U; i < stream->count; ++i) {
        const nx_stream_slot_t* slot = &stream->slots[i];
        if (slot->state != NX_STREAM_SLOT_FREE ||
            slot->capacity != BLOCK_BYTES ||
            !independent(state, slot->data, BLOCK_BYTES, _Alignof(uint16_t)) ||
            nx_io_dispatch_overlap(slot->data, BLOCK_BYTES, stream,
                                   sizeof(*stream)) ||
            nx_io_dispatch_overlap(slot->data, BLOCK_BYTES, stream->slots,
                                   metadata))
            return NX_ERROR_INVALID;
        for (size_t earlier = 0U; earlier < i; ++earlier) {
            if (nx_io_dispatch_overlap(slot->data, BLOCK_BYTES,
                                       stream->slots[earlier].data,
                                       BLOCK_BYTES))
                return NX_ERROR_INVALID;
        }
    }
    return NX_SUCCESS;
}

/** \brief Prime the periodic timer with the ADC disarmed during UG. */
static bool arm(nx_stm32f1_adc_continuous_t* state, uint32_t arr) {
    const uint32_t source = (uint32_t)(uintptr_t)&ADC1->DR;
    const uint32_t address = (uint32_t)(uintptr_t)state->stage;
    NX_STM32F1_WRITE(&TIM3->CR1, TIM_CR1_URS);
    NX_STM32F1_WRITE(&TIM3->CR2, TIM_CR2_MMS_0);
    NX_STM32F1_WRITE(&TIM3->CNT, 0U);
    NX_STM32F1_WRITE(&TIM3->PSC, 7U);
    NX_STM32F1_WRITE(&TIM3->ARR, arr);
    NX_STM32F1_WRITE(&TIM3->EGR, TIM_EGR_UG);
    NX_STM32F1_WRITE(&TIM3->SR, 0U);
    NX_STM32F1_WRITE(&TIM3->CR2, TIM_CR2_MMS_1);
    WRITE_REG(ADC1->SR, 0U);
    NX_STM32F1_WRITE(&DMA1_Channel1->CPAR, source);
    NX_STM32F1_WRITE(&DMA1_Channel1->CMAR, address);
    NX_STM32F1_WRITE(&DMA1_Channel1->CNDTR, 2U * NX_STM32F1_ADC_HALF);
    NX_STM32F1_WRITE(&DMA1_Channel1->CCR, DMA_MODE);
    nx_arch_dsb();
    if (TIM3->PSC != 7U || TIM3->ARR != arr || TIM3->CR1 != TIM_CR1_URS ||
        TIM3->CR2 != TIM_CR2_MMS_1 || TIM3->DIER != 0U ||
        DMA1_Channel1->CPAR != source || DMA1_Channel1->CMAR != address ||
        DMA1_Channel1->CNDTR != 2U * NX_STM32F1_ADC_HALF ||
        DMA1_Channel1->CCR != DMA_MODE ||
        !nx_stm32f1_write_masked(&DMA1_Channel1->CCR, DMA_CCR_EN, DMA_CCR_EN))
        return false;
    WRITE_REG(ADC1->CR2, ADC_ARMED);
    nx_arch_dsb();
    if (ADC1->CR2 != ADC_ARMED)
        return false;
    NX_STM32F1_ADC_NVIC(EnableIRQ)(DMA_IRQ);
    return NX_STM32F1_ADC_NVIC(GetEnableIRQ)(DMA_IRQ) &&
           nx_stm32f1_write_masked(&TIM3->CR1, TIM_CR1_CEN, TIM_CR1_CEN);
}

static nx_result_t start(void* context, nx_stream_t* stream, uint32_t hz) {
    nx_stm32f1_adc_continuous_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || hz == 0U)
        return NX_ERROR_INVALID;
    if ((state->effects & READY) == 0U)
        return NX_ERROR_STATE;
    if (state->stream != NULL)
        return NX_ERROR_BUSY;
    if (hz > MAX_SCAN_HZ || TIMER_HZ % hz != 0U ||
        TIMER_HZ / hz > UINT16_MAX + 1U || hz * state->scan_ticks >= ADC_HZ)
        return NX_ERROR_UNSUPPORTED;
    nx_result_t result = validate_stream(state, stream);
    if (result != NX_SUCCESS)
        return result;
    if (!clocks_live() || !lane_idle() || !irq_idle(DMA_IRQ) ||
        !irq_idle(TIM3_IRQn) || (TIM3->CR1 & TIM_CR1_CEN) != 0U ||
        ADC1->CR1 != ADC_CR1_SCAN || ADC1->SQR1 != ADC_SQR1_L_0 ||
        ADC1->SQR3 != (1U << ADC_SQR3_SQ2_Pos))
        return NX_ERROR_IO;

    /* Power-down on successful withdrawal means a later session recalibrates.
     */
    if (ADC1->CR2 == 0U) {
        LL_ADC_REG_SetTriggerSource(ADC1, LL_ADC_REG_TRIG_SOFTWARE);
        result = nx_stm32f1_adc_calibrate(ADC1, ADC_IDLE);
        if (result != NX_SUCCESS) {
            (void)nx_stm32f1_adc_power_down(ADC1);
            return result;
        }
    }
    if (ADC1->CR2 != ADC_IDLE)
        return NX_ERROR_IO;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    state->stream = stream;
    state->second_half = false;
    state->fault = NX_SUCCESS;
    state->effects &= (uint8_t)~STOPPING;
    state->effects |= ACTIVE | TIMER_DIRTY;
    if (!arm(state, (TIMER_HZ / hz) - 1U)) {
        state->fault = NX_ERROR_IO;
        (void)detach(state);
    }
    nx_arch_irq_restore(saved);
    /* After attachment, report faults by service and join storage via stop. */
    return NX_SUCCESS;
}

static bool opposite_half_active(bool second) {
    const uint32_t remaining = READ_REG(DMA1_Channel1->CNDTR);
    if (second)
        return remaining > NX_STM32F1_ADC_HALF &&
               remaining <= 2U * NX_STM32F1_ADC_HALF;
    return remaining != 0U && remaining <= NX_STM32F1_ADC_HALF;
}

static void fail_block(nx_stm32f1_adc_continuous_t* state, nx_result_t fault) {
    nx_stream_note_loss(state->stream, 1U);
    state->fault = fault;
    (void)detach(state);
}

void nx_stm32f1_adc_continuous_irq(nx_stm32f1_adc_continuous_t* state) {
    if (state == NULL || (state->effects & (ACTIVE | STOPPING)) != ACTIVE ||
        state->fault != NX_SUCCESS)
        return;
    const uint32_t flags = DMA1->ISR & DMA_FLAGS;
    if (flags == 0U)
        return;
    const bool second = state->second_half;
    if (flags != (second ? DMA_ISR_TCIF1 : DMA_ISR_HTIF1) ||
        !opposite_half_active(second)) {
        fail_block(state, NX_ERROR_IO);
        return;
    }
    NX_STM32F1_WRITE(&DMA1->IFCR, second ? DMA_IFCR_CTCIF1 : DMA_IFCR_CHTIF1);
    state->second_half = !second;
    nx_stream_fill_t fill;
    const nx_result_t reserved = nx_stream_reserve(state->stream, &fill);
    if (reserved == NX_ERROR_OVERFLOW)
        return; /* The stream records this exact dropped boundary. */
    if (reserved != NX_SUCCESS) {
        fail_block(state,
                   reserved == NX_ERROR_EXHAUSTED ? reserved : NX_ERROR_IO);
        return;
    }

    nx_arch_dmb();
    const volatile uint16_t* half =
        &state->stage[second ? NX_STM32F1_ADC_HALF : 0U];
    for (size_t i = 0U; i < NX_STM32F1_ADC_HALF; ++i) {
        const uint16_t sample = half[i];
        memcpy(fill.data + i * sizeof(sample), &sample, sizeof(sample));
    }
    nx_arch_dmb();
    /* After W1C, a new flag or changed half means DMA might have lapped the
     * copy. Consumer RAM is never a DMA target, so abort safely even if detach
     * fails. */
    if (!opposite_half_active(second) || (DMA1->ISR & DMA_FLAGS) != 0U ||
        nx_stream_publish(state->stream, &fill, BLOCK_BYTES,
                          NX_STREAM_BOUNDARY_TRIGGER) != NX_SUCCESS) {
        (void)nx_stream_abort(state->stream, &fill, true);
        fail_block(state, NX_ERROR_IO);
    }
}

static nx_result_t stop(void* context) {
    nx_stm32f1_adc_continuous_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    if (state->stream != NULL) {
        state->effects |= STOPPING;
        if ((state->effects & ACTIVE) != 0U && !detach(state)) {
            result = NX_ERROR_BUSY;
        } else {
            result = nx_stream_stop(state->stream);
            if (result == NX_SUCCESS)
                state->stream = NULL;
        }
    }
    nx_arch_irq_restore(saved);
    return result;
}

static nx_result_t service(void* context) {
    const nx_stm32f1_adc_continuous_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = state->stream == NULL ? NX_ERROR_STATE : state->fault;
    if (result == NX_SUCCESS && (state->effects & STOPPING) != 0U)
        result = NX_ERROR_BUSY;
    nx_arch_irq_restore(saved);
    return result;
}

nx_result_t
nx_stm32f1_adc_continuous_close(nx_stm32f1_adc_continuous_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (state->stream != NULL)
        return NX_ERROR_BUSY;
    state->effects &= (uint8_t)~READY;
    if ((state->effects & IRQ_OWNED) != 0U) {
        if (!irq_idle(DMA_IRQ))
            return NX_ERROR_BUSY;
        NX_STM32F1_ADC_NVIC(SetPriority)(DMA_IRQ, state->previous_priority);
        if (NX_STM32F1_ADC_NVIC(GetPriority)(DMA_IRQ) !=
            state->previous_priority)
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~IRQ_OWNED;
    }
    const nx_result_t result = nx_stm32f1_adc_close(&state->adc);
    if (result != NX_SUCCESS)
        return result;
    if ((state->effects & TIMER_DIRTY) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM3RST,
                                     RCC_APB1RSTR_TIM3RST) ||
            !nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM3RST,
                                     0U) ||
            !timer_idle())
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~TIMER_DIRTY;
    }
    if ((state->effects & TIMER_GATE) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM3EN, 0U))
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~TIMER_GATE;
    }
    if ((state->effects & DMA_GATE) != 0U &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA1EN, 0U))
        return NX_ERROR_IO;
    state->effects = 0U;
    return NX_SUCCESS;
}

static nx_result_t info(const void* context, nx_adc_info_t* out) {
    const nx_stm32f1_adc_continuous_t* state = context;
    if (state == NULL ||
        !independent(state, out, sizeof(*out), _Alignof(nx_adc_info_t)))
        return NX_ERROR_INVALID;
    const nx_result_t result =
        nx_stm32f1_adc_info(&state->adc, out, &nx_stm32f1_adc_continuous_ops);
    if (result == NX_SUCCESS)
        out->channel_count = NX_STM32F1_ADC_CONTINUOUS_RANKS;
    return result;
}

static nx_result_t sequence(const void* context, nx_adc_sequence_info_t* out) {
    const nx_stm32f1_adc_continuous_t* state = context;
    if (state == NULL || !independent(state, out, sizeof(*out),
                                      _Alignof(nx_adc_sequence_info_t)))
        return NX_ERROR_INVALID;
    const nx_result_t result = nx_stm32f1_adc_sequence_info(
        &state->adc, out, &nx_stm32f1_adc_continuous_ops);
    if (result == NX_SUCCESS) {
        out->channel_count = NX_STM32F1_ADC_CONTINUOUS_RANKS;
        out->scan_ticks = state->scan_ticks;
    }
    return result;
}

const nx_adc_ops_t nx_stm32f1_adc_continuous_ops = {
    .info = info,
    .stream_start = start,
    .stream_stop = stop,
    .stream_service = service,
    .sequence_info = sequence,
};
