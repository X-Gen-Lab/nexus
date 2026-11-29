/**
 * \file            injected.c
 * \brief           Bounded F103RB ADC1 software-triggered injected group
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/adc/injected.h"
#include "dispatch_checks.h"
#include "drivers/adc/regular_calibration.h"
#include "drivers/adc/regular_poll.h"

#ifndef STM32F103xB
#error "Injected ADC1 requires the reviewed F103xB converter layout"
#endif

#define INJECTED_RANKS    2U
#define INJECTED_SEQUENCE (ADC_JSQR_JL_0 | ADC_JSQR_JSQ4_0)
#define INJECTED_IDLE                                                          \
    (LL_ADC_REG_TRIG_SOFTWARE | ADC_CR2_JEXTSEL | ADC_CR2_ADON)

nx_result_t nx_stm32f1_adc_injected_prepare(nx_stm32f1_adc_injected_t* state,
                                            uint32_t apb2_hz,
                                            uint32_t reference_mv,
                                            uint32_t first, uint32_t second) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    nx_result_t result = nx_stm32f1_adc_prepare_scan(
        &state->adc, apb2_hz, reference_mv, first, second, &state->scan_ticks);
    if (result != NX_SUCCESS)
        return result;

    /* The converter is idle and calibrated. Keep both trigger gates off. */
    LL_ADC_INJ_SetSequencerLength(ADC1, LL_ADC_INJ_SEQ_SCAN_ENABLE_2RANKS);
    LL_ADC_INJ_SetSequencerRanks(ADC1, LL_ADC_INJ_RANK_1, LL_ADC_CHANNEL_0);
    LL_ADC_INJ_SetSequencerRanks(ADC1, LL_ADC_INJ_RANK_2, LL_ADC_CHANNEL_1);
    LL_ADC_INJ_SetTriggerSource(ADC1, LL_ADC_INJ_TRIG_SOFTWARE);
    nx_arch_dsb();
    if (READ_REG(ADC1->JSQR) != INJECTED_SEQUENCE ||
        READ_REG(ADC1->CR2) != INJECTED_IDLE)
        return NX_ERROR_IO;
    state->ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_adc_injected_close(nx_stm32f1_adc_injected_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL)
        return NX_ERROR_INVALID;
    state->ready = false;
    const nx_result_t result = nx_stm32f1_adc_close(&state->adc);
    if (result == NX_SUCCESS)
        state->faulted = false;
    return result;
}

static bool independent(const nx_stm32f1_adc_injected_t* state, const void* ptr,
                        size_t bytes, size_t alignment) {
    return nx_io_dispatch_span(ptr, bytes, alignment) &&
           !nx_io_dispatch_overlap(ptr, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(ptr, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(ptr, bytes, ADC1, sizeof(*ADC1)) &&
           !nx_io_dispatch_overlap(ptr, bytes, &nx_stm32f1_adc_injected_ops,
                                   sizeof(nx_stm32f1_adc_injected_ops));
}

static nx_result_t failed(nx_stm32f1_adc_injected_t* state,
                          nx_result_t result) {
    state->faulted = true;
    return (RCC->APB2ENR & RCC_APB2ENR_ADC1EN) != 0U &&
                   nx_stm32f1_adc_power_down(ADC1)
               ? result
               : NX_ERROR_IO;
}

static nx_result_t pair_before(nx_time_us_t deadline, uint16_t values[2]) {
    LL_ADC_INJ_StartConversionSWStart(ADC1);
    nx_arch_dsb();
    for (unsigned poll = 0U; poll < ADC_REGULAR_POLLS; ++poll) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            break;
        const uint32_t flags = READ_REG(ADC1->SR);
        if ((flags & (ADC_SR_JSTRT | ADC_SR_JEOC)) !=
            (ADC_SR_JSTRT | ADC_SR_JEOC))
            continue;
        /* This fixed pair uses JDR1 and JDR2. The LL rank helper computes
         * a 32-bit address, which cannot represent a host register model. */
        const uint32_t first = READ_REG(ADC1->JDR1);
        const uint32_t second = READ_REG(ADC1->JDR2);
        if (first > 0x0fffU || second > 0x0fffU)
            return NX_ERROR_IO;
        values[0] = (uint16_t)first;
        values[1] = (uint16_t)second;
        return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t sample(void* context, uint16_t* samples, size_t capacity,
                          nx_time_us_t deadline, size_t* count) {
    nx_stm32f1_adc_injected_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || capacity < INJECTED_RANKS ||
        capacity > SIZE_MAX / sizeof(*samples) ||
        !independent(state, samples, capacity * sizeof(*samples),
                     _Alignof(uint16_t)) ||
        !independent(state, count, sizeof(*count), _Alignof(size_t)) ||
        nx_io_dispatch_overlap(samples, capacity * sizeof(*samples), count,
                               sizeof(*count)))
        return NX_ERROR_INVALID;
    *count = 0U;
    if (!state->ready || state->faulted)
        return NX_ERROR_STATE;
    if (deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_UNSUPPORTED;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (!nx_stm32f1_adc_hsi8_clock() ||
        (RCC->APB2ENR & (RCC_APB2ENR_ADC1EN | RCC_APB2ENR_ADC2EN)) !=
            RCC_APB2ENR_ADC1EN ||
        ADC1->CR1 != ADC_CR1_SCAN || ADC1->CR2 != INJECTED_IDLE ||
        ADC1->JSQR != INJECTED_SEQUENCE || ADC1->JOFR1 != 0U ||
        ADC1->JOFR2 != 0U)
        return failed(state, NX_ERROR_IO);

    WRITE_REG(ADC1->SR, 0U);
    nx_arch_dsb();
    if (READ_REG(ADC1->SR) != 0U)
        return failed(state, NX_ERROR_IO);
    uint16_t captured[INJECTED_RANKS];
    nx_result_t result = pair_before(deadline, captured);
    if (result != NX_SUCCESS)
        return failed(state, result);

    /* Never rewrite unchanged ADON=1. F1 may start a regular conversion. */
    if (READ_BIT(ADC1->CR2, ADC_CR2_JEXTTRIG) != 0U)
        LL_ADC_INJ_StopConversionExtTrig(ADC1);
    WRITE_REG(ADC1->SR, 0U);
    nx_arch_dsb();
    if (READ_REG(ADC1->CR2) != INJECTED_IDLE || READ_REG(ADC1->SR) != 0U)
        return failed(state, NX_ERROR_IO);
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    samples[0] = captured[0];
    samples[1] = captured[1];
    *count = INJECTED_RANKS;
    return NX_SUCCESS;
}

static nx_result_t info(const void* context, nx_adc_info_t* out) {
    const nx_stm32f1_adc_injected_t* state = context;
    if (state == NULL ||
        !independent(state, out, sizeof(*out), _Alignof(nx_adc_info_t)))
        return NX_ERROR_INVALID;
    const nx_result_t result =
        nx_stm32f1_adc_info(&state->adc, out, &nx_stm32f1_adc_injected_ops);
    if (result == NX_SUCCESS)
        out->channel_count = INJECTED_RANKS;
    return result;
}

static nx_result_t sequence(const void* context, nx_adc_sequence_info_t* out) {
    const nx_stm32f1_adc_injected_t* state = context;
    if (state == NULL || !independent(state, out, sizeof(*out),
                                      _Alignof(nx_adc_sequence_info_t)))
        return NX_ERROR_INVALID;
    const nx_result_t result = nx_stm32f1_adc_sequence_info(
        &state->adc, out, &nx_stm32f1_adc_injected_ops);
    if (result == NX_SUCCESS) {
        out->channel_count = INJECTED_RANKS;
        out->scan_ticks = state->scan_ticks;
    }
    return result;
}

const nx_adc_ops_t nx_stm32f1_adc_injected_ops = {
    .info = info,
    .sample = sample,
    .sequence_info = sequence,
};
