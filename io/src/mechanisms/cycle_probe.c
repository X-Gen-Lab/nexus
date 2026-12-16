/**
 * \file            cycle_probe.c
 * \brief           Optional raw cycle collection and snapshot.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-17
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/cycle_probe.h"
#include "dispatch_checks.h"
#include "nexus/arch/arch.h"

/** \brief Diagnostic counters never acquire a new meaning by wrapping. */
static void increment(uint32_t* value) {
    if (*value != UINT32_MAX) {
        ++*value;
    }
}
/** \brief Tokens never share storage with their producer metadata. */
static bool pair_valid(const nx_io_cycle_probe_t* probe,
                       const nx_io_cycle_token_t* token) {
    return nx_io_dispatch_span(probe, sizeof(*probe),
                               _Alignof(nx_io_cycle_probe_t)) &&
           nx_io_dispatch_span(token, sizeof(*token),
                               _Alignof(nx_io_cycle_token_t)) &&
           !nx_io_dispatch_overlap(probe, sizeof(*probe), token,
                                   sizeof(*token));
}

nx_result_t nx_io_cycle_probe_begin(nx_io_cycle_probe_t* probe,
                                    nx_io_cycle_token_t* token) {
    if (!pair_valid(probe, token)) {
        return NX_ERROR_INVALID;
    }
    if (token->owner != NULL) {
        return NX_ERROR_STATE;
    }
    if (probe->observation.active) {
        increment(&probe->observation.reentries);
        return NX_ERROR_BUSY;
    }
    probe->observation.active = true;
    increment(&probe->observation.attempts);
    token->owner = probe;
    token->available = nx_arch_cycle_snapshot(&token->before);
    return NX_SUCCESS;
}

nx_result_t nx_io_cycle_probe_end(nx_io_cycle_probe_t* probe,
                                  nx_io_cycle_token_t* token) {
    if (!pair_valid(probe, token)) {
        return NX_ERROR_INVALID;
    }
    if (token->owner != probe || !probe->observation.active) {
        return NX_ERROR_STATE;
    }
    uint32_t after = 0U;
    bool available = nx_arch_cycle_snapshot(&after) && token->available;
    nx_io_cycle_observation_t* observation = &probe->observation;
    observation->last_available = available;
    observation->elapsed_known = false;
    if (available) {
        increment(&observation->raw_pairs);
        observation->last_begin = token->before;
        observation->last_end = after;
        observation->last_modulo_cycles = after - token->before;
        if (observation->last_modulo_cycles >
            observation->maximum_modulo_cycles) {
            observation->maximum_modulo_cycles =
                observation->last_modulo_cycles;
        }
    } else {
        increment(&observation->unavailable_pairs);
    }
    token->owner = NULL;
    token->available = false;
    observation->active = false;
    return NX_SUCCESS;
}

nx_result_t nx_io_cycle_probe_snapshot(const nx_io_cycle_probe_t* probe,
                                       nx_io_cycle_observation_t* out) {
    if (!nx_io_dispatch_span(probe, sizeof(*probe),
                             _Alignof(nx_io_cycle_probe_t)) ||
        !nx_io_dispatch_span(out, sizeof(*out),
                             _Alignof(nx_io_cycle_observation_t)) ||
        nx_io_dispatch_overlap(probe, sizeof(*probe), out, sizeof(*out))) {
        return NX_ERROR_INVALID;
    }
    if (nx_arch_in_isr() || !nx_arch_is_privileged()) {
        return NX_ERROR_CONTEXT;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    *out = probe->observation;
    out->elapsed_known = false;
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}
