/**
 * \file            events.c
 * \brief           F103RB run-mode comparator IRQ and bounded EXTI events.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/pvd/events.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "system/platform.h"

#ifndef STM32F103xB
#error "STM32F1 PVD IRQ requires the reviewed F103xB device"
#endif

#define PVD_LINE (UINT32_C(1) << 16U)

/** \brief Reject wrapped, misaligned and peripheral spans before reading. */
static bool span(const void* data, size_t bytes, size_t alignment) {
    const uintptr_t begin = (uintptr_t)data;
    if (!nx_io_dispatch_span(data, bytes, alignment))
        return false;
    const uintptr_t end = begin + bytes;
    return !(begin < UINT32_C(0x60000000) && end > UINT32_C(0x40000000)) &&
           !(begin < UINT32_C(0xf0000000) && end > UINT32_C(0xe0000000));
}

static bool vector_idle(void) {
    return !NVIC_GetEnableIRQ(PVD_IRQn) && !NVIC_GetPendingIRQ(PVD_IRQn) &&
           !NVIC_GetActive(PVD_IRQn);
}

nx_result_t
nx_stm32f1_pvd_events_admit(const nx_stm32f1_pvd_events_t* state,
                            const nx_stm32f1_pvd_events_config_t* config) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!span(state, sizeof(*state), _Alignof(nx_stm32f1_pvd_events_t)) ||
        !span(config, sizeof(*config),
              _Alignof(nx_stm32f1_pvd_events_config_t)) ||
        config->capacity == 0U || config->capacity > 4096U ||
        config->edge < NX_EXTI_RISING || config->edge > NX_EXTI_BOTH ||
        config->priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    size_t bytes = config->capacity * sizeof(*config->storage);
    if (!span(config->storage, bytes, _Alignof(nx_exti_event_t)) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config,
                               sizeof(*config)) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config->storage, bytes) ||
        nx_io_dispatch_overlap(config, sizeof(*config), config->storage, bytes))
        return NX_ERROR_INVALID;
    return state->config == NULL ? nx_stm32f1_pvd_admit(&state->comparator,
                                                        config->threshold_code)
                                 : NX_ERROR_BUSY;
}

nx_result_t
nx_stm32f1_pvd_events_prepare(nx_stm32f1_pvd_events_t* state,
                              const nx_stm32f1_pvd_events_config_t* config) {
    nx_result_t result = nx_stm32f1_pvd_events_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    state->config = config;
    result = nx_stm32f1_pvd_prepare(&state->comparator, config->threshold_code);
    if (result != NX_SUCCESS)
        return result;
    state->saved_priority = (uint8_t)NVIC_GetPriority(PVD_IRQn);
    state->source_owned = true;
    if (!nx_stm32f1_write_masked(&EXTI->RTSR, PVD_LINE,
                                 (config->edge & NX_EXTI_RISING) != 0 ? PVD_LINE
                                                                      : 0U) ||
        !nx_stm32f1_write_masked(
            &EXTI->FTSR, PVD_LINE,
            (config->edge & NX_EXTI_FALLING) != 0 ? PVD_LINE : 0U))
        return NX_ERROR_IO;
    /* The comparator may transition during setup. Only the armed IRQ counts. */
    NX_STM32F1_WRITE(&EXTI->PR, PVD_LINE);
    NVIC_ClearPendingIRQ(PVD_IRQn);
    nx_arch_dsb();
    if ((EXTI->PR & PVD_LINE) != 0U || !vector_idle())
        return NX_ERROR_IO;
    NVIC_SetPriority(PVD_IRQn, config->priority);
    if (NVIC_GetPriority(PVD_IRQn) != config->priority)
        return NX_ERROR_IO;
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (nx_stm32f1_write_masked(&EXTI->IMR, PVD_LINE, PVD_LINE)) {
        NVIC_EnableIRQ(PVD_IRQn);
        nx_arch_dsb();
        nx_arch_isb();
        state->live = NVIC_GetEnableIRQ(PVD_IRQn) != 0U;
    }
    nx_arch_irq_restore(mask);
    return state->live ? NX_SUCCESS : NX_ERROR_IO;
}

void nx_stm32f1_pvd_events_irq(nx_stm32f1_pvd_events_t* state) {
    if (state == NULL || !state->live ||
        (EXTI->PR & EXTI->IMR & PVD_LINE) == 0U)
        return;
    NX_STM32F1_WRITE(&EXTI->PR, PVD_LINE);
    const nx_stm32f1_pvd_events_config_t* config = state->config;
    if (!nx_stm32f1_exti_ring_can_push(&state->ring, config->capacity))
        return;
    bool below;
    if (!nx_stm32f1_system_live() ||
        nx_stm32f1_pvd_level(&state->comparator, &below) != NX_SUCCESS) {
        state->ring.loss = true;
        return;
    }
    nx_exti_edge_t edge = config->edge;
    if (edge == NX_EXTI_BOTH)
        edge = below ? NX_EXTI_RISING : NX_EXTI_FALLING;
    nx_stm32f1_exti_ring_push(&state->ring, config->storage, config->capacity,
                              edge);
}

static bool independent(const nx_stm32f1_pvd_events_t* state, const void* data,
                        size_t bytes, size_t alignment) {
    const nx_stm32f1_pvd_events_config_t* config = state->config;
    return span(data, bytes, alignment) &&
           !nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(data, bytes, config, sizeof(*config)) &&
           !nx_io_dispatch_overlap(data, bytes, config->storage,
                                   config->capacity * sizeof(*config->storage));
}

static nx_result_t read_events(void* context, nx_exti_event_t* events,
                               size_t capacity, size_t* count) {
    nx_stm32f1_pvd_events_t* state = context;
    if (!nx_arch_is_privileged() || nx_arch_in_isr())
        return NX_ERROR_CONTEXT;
    if (!state->live)
        return NX_ERROR_STATE;
    if (capacity == 0U || capacity > SIZE_MAX / sizeof(*events) ||
        !independent(state, events, capacity * sizeof(*events),
                     _Alignof(nx_exti_event_t)) ||
        !independent(state, count, sizeof(*count), _Alignof(size_t)) ||
        nx_io_dispatch_overlap(events, capacity * sizeof(*events), count,
                               sizeof(*count)))
        return NX_ERROR_INVALID;
    return nx_stm32f1_exti_ring_read(&state->ring, state->config->storage,
                                     state->config->capacity, events, capacity,
                                     count);
}

static nx_result_t level(const void* context, bool* below) {
    const nx_stm32f1_pvd_events_t* state = context;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (!state->live)
        return NX_ERROR_STATE;
    if (!independent(state, below, sizeof(*below), _Alignof(bool)))
        return NX_ERROR_INVALID;
    return nx_stm32f1_pvd_level(&state->comparator, below);
}

/** \brief Withdraw EXTI16 while comparator ownership remains live. */
static bool withdraw(uint8_t priority) {
    NVIC_DisableIRQ(PVD_IRQn);
    if (!nx_stm32f1_write_masked(&EXTI->IMR, PVD_LINE, 0U) ||
        !nx_stm32f1_write_masked(&EXTI->RTSR, PVD_LINE, 0U) ||
        !nx_stm32f1_write_masked(&EXTI->FTSR, PVD_LINE, 0U))
        return false;
    NX_STM32F1_WRITE(&EXTI->PR, PVD_LINE);
    NVIC_ClearPendingIRQ(PVD_IRQn);
    NVIC_SetPriority(PVD_IRQn, priority);
    nx_arch_dsb();
    return (EXTI->PR & PVD_LINE) == 0U && vector_idle() &&
           NVIC_GetPriority(PVD_IRQn) == priority;
}

nx_result_t nx_stm32f1_pvd_events_close(nx_stm32f1_pvd_events_t* state) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!span(state, sizeof(*state), _Alignof(nx_stm32f1_pvd_events_t)))
        return NX_ERROR_INVALID;
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    state->live = false;
    if (state->source_owned && withdraw(state->saved_priority))
        state->source_owned = false;
    nx_arch_irq_restore(mask);
    if (state->source_owned)
        return NX_ERROR_IO;
    const nx_result_t stopped = nx_stm32f1_pvd_close(&state->comparator);
    if (stopped == NX_SUCCESS)
        *state = (nx_stm32f1_pvd_events_t){0};
    return stopped;
}

static nx_result_t stop(void* context) {
    return nx_stm32f1_pvd_events_close(context);
}

const nx_exti_ops_t nx_stm32f1_pvd_events_ops = {
    .read = read_events,
    .stop = stop,
    .level = level,
};
