/**
 * \file gd_exti_impl.h
 * \brief GD32 external interrupt line and vector ownership.
 * \author Nexus Team
 */
#include "dispatch_checks.h"

#ifndef NX_GD32_EXTI_ACK
#define NX_GD32_EXTI_ACK(mask) (EXTI_PD = (mask))
#endif

/* Each bit is retained until its particular hardware effect is withdrawn. */
static uint32_t s_claimed_lines, s_live_lines, s_owned_vectors;
static uint8_t s_previous_priority[7];
static bool s_gate_owned;
/* An already running external pad source may legitimately use an initially
 * gated mux. Preserve that baseline while detecting new outside claimants. */
static uint32_t s_preexisting_sources;

static bool lifecycle_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static uint32_t bit(unsigned line) {
    return UINT32_C(1) << line;
}
static unsigned vector_index(unsigned line) {
    return line < 5U ? line : (line < 10U ? 5U : 6U);
}
static uint32_t vector_lines(unsigned line) {
    return line < 5U ? bit(line)
                     : (line < 10U ? UINT32_C(0x3e0) : UINT32_C(0xfc00));
}
static IRQn_Type line_irq(unsigned line) {
    static const IRQn_Type irqs[] = {EXTI0_IRQn,    EXTI1_IRQn, EXTI2_IRQn,
                                     EXTI3_IRQn,    EXTI4_IRQn, EXTI5_9_IRQn,
                                     EXTI10_15_IRQn};
    return irqs[vector_index(line)];
}
static volatile uint32_t* source_register(unsigned line) {
    return (volatile uint32_t*)(uintptr_t)(NX_GD_EXTI_MUX + 8U +
                                           ((line / 4U) * 4U));
}
static bool banks_live(const nx_gd_exti_config_t* config) {
    return gpio_gate(config) != 0U && gpio_reset(config) == 0U &&
           (RCU_APB2EN & NX_GD_EXTI_MUX_GATE) != 0U &&
           (RCU_APB2RST & NX_GD_EXTI_MUX_RESET) == 0U;
}
/* A pending bit alone cannot identify the installed GPIO source. */
static bool pad_live(const nx_gd_exti_config_t* config) {
    const unsigned mux_shift = (config->line & 3U) * 4U;
    return banks_live(config) &&
           ((*source_register(config->line) >> mux_shift) & 15U) ==
               config->gpio_index &&
           pad_configured(config);
}
static bool locked(const nx_gd_exti_config_t* config) {
    const uint32_t fields = GPIO_LOCK_LKK | bit(config->line);
    return (GPIO_LOCK(config->gpio) & fields) == fields;
}

/** \brief Check a statically bound line without touching the peripheral. */
nx_result_t nx_gd_exti_admit(nx_gd_exti_state_t* state,
                             const nx_gd_exti_config_t* config) {
    if (!state || !config || !config->storage || config->capacity == 0U ||
        config->capacity > 4096U || config->line >= 16U ||
        config->gpio_index > NX_GD_EXTI_LAST_BANK ||
        config->gpio != GPIOA + UINT32_C(0x400) * config->gpio_index ||
        config->priority >= 16U || config->pull > 2U ||
        (config->edge != NX_EXTI_RISING && config->edge != NX_EXTI_FALLING &&
         config->edge != NX_EXTI_BOTH))
        return NX_ERROR_INVALID;
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    return state->config ? NX_ERROR_BUSY : NX_SUCCESS;
}

/** \brief Join the shared vector under PRIMASK before publishing the input. */
nx_result_t nx_gd_exti_prepare(nx_gd_exti_state_t* state,
                               const nx_gd_exti_config_t* config) {
    nx_result_t result = nx_gd_exti_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    const uint32_t line = bit(config->line),
                   group_lines = vector_lines(config->line);
    const IRQn_Type irq = line_irq(config->line);
    const unsigned group_index = vector_index(config->line);
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    result = NX_ERROR_BUSY;
    if (s_claimed_lines != s_live_lines || (s_claimed_lines & line) ||
        ((EXTI_INTEN | EXTI_EVEN | EXTI_RTEN | EXTI_FTEN | EXTI_PD) & line) ||
        (EXTI_INTEN & group_lines & ~s_live_lines) ||
        (RCU_APB2RST & NX_GD_EXTI_MUX_RESET) || gpio_reset(config) ||
        NVIC_GetActive(irq))
        goto done;
    if (!(s_live_lines & group_lines)) {
        if (NVIC_GetEnableIRQ(irq) || NVIC_GetPendingIRQ(irq))
            goto done;
    } else if (!NVIC_GetEnableIRQ(irq) ||
               NVIC_GetPriority(irq) != config->priority)
        goto done;
    if (!gpio_gate(config)) {
        result = NX_ERROR_STATE;
        goto done;
    }
    if (locked(config) || !available_pad(config))
        goto done;
    state->config = config;
    state->ring = (nx_exti_ring_t){0};
    if (!s_claimed_lines) {
        s_gate_owned = (RCU_APB2EN & NX_GD_EXTI_MUX_GATE) == 0U;
        s_preexisting_sources = (EXTI_INTEN | EXTI_EVEN) & UINT32_C(0xffff);
    }
    s_claimed_lines |= line;
    result = NX_ERROR_IO;
    if (s_gate_owned)
        RCU_APB2EN |= NX_GD_EXTI_MUX_GATE;
    nx_arch_dsb();
    if (!banks_live(config))
        goto done;
    const unsigned mux_shift = (config->line & 3U) * 4U;
    const uint32_t field = UINT32_C(15) << mux_shift;
    state->saved_mux = *source_register(config->line) & field;
    state->saved = true;
    if (!prepare_pad(state) ||
        !update_bits(source_register(config->line), field,
                     (uint32_t)config->gpio_index << mux_shift))
        goto done;
    state->line_owned = true;
    if (!update_bits(&EXTI_RTEN, line,
                     (config->edge & NX_EXTI_RISING) ? line : 0U) ||
        !update_bits(&EXTI_FTEN, line,
                     (config->edge & NX_EXTI_FALLING) ? line : 0U))
        goto done;
    if (!(s_owned_vectors & bit(group_index))) {
        s_previous_priority[group_index] = (uint8_t)NVIC_GetPriority(irq);
        s_owned_vectors |= bit(group_index);
        NVIC_SetPriority(irq, config->priority);
        if (NVIC_GetPriority(irq) != config->priority)
            goto done;
    }
    /* Edges that arrive after trigger configuration belong to this owner. */
    if (!update_bits(&EXTI_INTEN, line, line))
        goto done;
    NVIC_EnableIRQ(irq);
    nx_arch_dsb();
    if (NVIC_GetEnableIRQ(irq)) {
        s_live_lines |= line;
        state->live = true;
        result = NX_SUCCESS;
    }
done:
    nx_arch_irq_restore(mask);
    return result;
}

/** \brief Mask both triggers and retire only this line from the shared vector.
 */
nx_result_t nx_gd_exti_stop(void* context) {
    nx_gd_exti_state_t* state = context;
    if (!state)
        return NX_ERROR_INVALID;
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    const nx_gd_exti_config_t* config = state->config;
    if (!config)
        return NX_SUCCESS;
    const uint32_t line = bit(config->line),
                   group_lines = vector_lines(config->line);
    const IRQn_Type irq = line_irq(config->line);
    const unsigned group_index = vector_index(config->line);
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t result = NX_ERROR_IO;
    if (state->line_owned) {
        if (!update_bits(&EXTI_INTEN, line, 0U) ||
            !update_bits(&EXTI_RTEN, line, 0U) ||
            !update_bits(&EXTI_FTEN, line, 0U))
            goto done;
        NX_GD32_EXTI_ACK(line);
        nx_arch_dsb();
        if (EXTI_PD & line)
            goto done;
        state->line_owned = false;
    }
    state->live = false;
    s_live_lines &= ~line;
    if ((s_owned_vectors & bit(group_index)) && !(s_live_lines & group_lines)) {
        if (EXTI_INTEN & group_lines) {
            result = NX_ERROR_BUSY;
            goto done;
        }
        NVIC_DisableIRQ(irq);
        nx_arch_dsb();
        if (NVIC_GetEnableIRQ(irq) || NVIC_GetActive(irq))
            goto done;
        NVIC_ClearPendingIRQ(irq);
        NVIC_SetPriority(irq, s_previous_priority[group_index]);
        nx_arch_dsb();
        if (NVIC_GetPendingIRQ(irq) ||
            NVIC_GetPriority(irq) != s_previous_priority[group_index])
            goto done;
        s_owned_vectors &= ~bit(group_index);
    }
    result = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return result;
}

/** \brief Restore known pin and mux values, then return the last mux clock
 * lease.
 */
nx_result_t nx_gd_exti_close(nx_gd_exti_state_t* state) {
    nx_result_t result = nx_gd_exti_stop(state);
    if (result != NX_SUCCESS || !state->config)
        return result;
    const nx_gd_exti_config_t* config = state->config;
    const uint32_t line = bit(config->line);
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    result = NX_ERROR_IO;
    if (state->saved) {
        if (!banks_live(config))
            goto done;
        if (locked(config)) {
            result = NX_ERROR_BUSY;
            goto done;
        }
        const uint32_t field = UINT32_C(15) << ((config->line & 3U) * 4U);
        if (!restorable(*source_register(config->line) & field,
                        (uint32_t)config->gpio_index
                            << ((config->line & 3U) * 4U),
                        state->saved_mux) ||
            !pad_restorable(state)) {
            result = NX_ERROR_BUSY;
            goto done;
        }
        if (!update_bits(source_register(config->line), field,
                         state->saved_mux) ||
            !restore_pad(state))
            goto done;
        state->saved = false;
    }
    if (s_claimed_lines == line && s_gate_owned) {
        if ((EXTI_INTEN | EXTI_EVEN) & UINT32_C(0xffff) &
            ~(s_claimed_lines | s_preexisting_sources)) {
            result = NX_ERROR_BUSY;
            goto done;
        }
        if (!update_bits(&RCU_APB2EN, NX_GD_EXTI_MUX_GATE, 0U))
            goto done;
        s_gate_owned = false;
    }
    s_claimed_lines &= ~line;
    state->config = NULL;
    result = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return result;
}

/** \brief Acknowledge only active selected publishers in this IRQ snapshot. */
void nx_gd_exti_dispatch(nx_gd_exti_state_t* const* ports, size_t count,
                         uint32_t mask) {
    const uint32_t pending = EXTI_PD & EXTI_INTEN & mask & s_live_lines;
    if (!pending)
        return;
    NX_GD32_EXTI_ACK(pending);
    nx_arch_dsb();
    for (size_t i = 0U; i < count; ++i) {
        nx_gd_exti_state_t* state = ports[i];
        if (!state->live)
            continue;
        const nx_gd_exti_config_t* config = state->config;
        if (!(pending & bit(config->line)))
            continue;
        if (!pad_live(config)) {
            state->ring.loss = true;
            continue;
        }
        if (!nx_exti_ring_can_push(&state->ring, config->capacity))
            continue;
        nx_exti_edge_t edge = config->edge;
        if (edge == NX_EXTI_BOTH)
            edge = (GPIO_ISTAT(config->gpio) & bit(config->line))
                       ? NX_EXTI_RISING
                       : NX_EXTI_FALLING;
        nx_exti_ring_push(&state->ring, config->storage, config->capacity,
                          edge);
    }
}

static bool independent(const nx_gd_exti_state_t* state, const void* value,
                        size_t bytes, size_t alignment) {
    const nx_gd_exti_config_t* config = state->config;
    return nx_io_dispatch_span(value, bytes, alignment) &&
           !nx_io_dispatch_overlap(value, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(value, bytes, config, sizeof(*config)) &&
           !nx_io_dispatch_overlap(value, bytes, config->storage,
                                   config->capacity *
                                       sizeof(*config->storage)) &&
           !nx_io_dispatch_overlap(
               value, bytes, (const void*)(uintptr_t)config->gpio, 0x400U) &&
           !nx_io_dispatch_overlap(value, bytes, (const void*)(uintptr_t)EXTI,
                                   0x400U) &&
           !nx_io_dispatch_overlap(
               value, bytes, (const void*)(uintptr_t)NX_GD_EXTI_MUX, 0x400U) &&
           !nx_io_dispatch_overlap(value, bytes, (const void*)(uintptr_t)RCU,
                                   0x400U);
}
nx_result_t nx_gd_exti_read(void* context, nx_exti_event_t* events,
                            size_t capacity, size_t* count) {
    nx_gd_exti_state_t* state = context;
    if (!nx_arch_is_privileged() || nx_arch_in_isr())
        return NX_ERROR_CONTEXT;
    if (!state || !state->live)
        return NX_ERROR_STATE;
    if (!capacity || capacity > SIZE_MAX / sizeof(*events) ||
        !independent(state, events, capacity * sizeof(*events),
                     _Alignof(nx_exti_event_t)) ||
        !independent(state, count, sizeof(*count), _Alignof(size_t)) ||
        nx_io_dispatch_overlap(events, capacity * sizeof(*events), count,
                               sizeof(*count)))
        return NX_ERROR_INVALID;
    return nx_exti_ring_read(&state->ring, state->config->storage,
                             state->config->capacity, events, capacity, count);
}
nx_result_t nx_gd_exti_level(const void* context, bool* high) {
    const nx_gd_exti_state_t* state = context;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (!state || !state->live)
        return NX_ERROR_STATE;
    if (!independent(state, high, sizeof(*high), _Alignof(bool)))
        return NX_ERROR_INVALID;
    if (!pad_live(state->config))
        return NX_ERROR_IO;
    *high = (GPIO_ISTAT(state->config->gpio) & bit(state->config->line)) != 0U;
    return NX_SUCCESS;
}
