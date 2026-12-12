/**
 * \file            stream.c
 *
 * \brief           Native stream storage validation and loss accounting.
 *
 * \author          Nexus Team
 *
 * \version         1.0.0
 *
 * \date            2026-10-10
 *
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "provider.h"

/** \brief Validate exact initialized storage before retaining a stream. */
nx_result_t nx_native_stream_attach(nx_stream_t* stream, size_t unit) {
    if (unit == 0 || stream == NULL || stream->slots == NULL ||
        stream->count == 0 ||
        stream->count > SIZE_MAX / sizeof(nx_stream_slot_t)) {
        return NX_ERROR_INVALID;
    }
    for (size_t i = 0; i < stream->count; ++i) {
        const nx_stream_slot_t* slot = &stream->slots[i];
        if (slot->data == NULL || slot->capacity < unit ||
            slot->capacity % unit != 0 ||
            (unit != 1 && (uintptr_t)slot->data % _Alignof(uint16_t) != 0)) {
            return NX_ERROR_INVALID;
        }
        if (slot->state != NX_STREAM_SLOT_FREE) {
            return NX_ERROR_BUSY;
        }
    }
    stream->stopping = false;
    return NX_SUCCESS;
}

/** \brief Retain aggregate loss without overwriting any held block. */
void nx_native_stream_loss(nx_stream_t* stream) {
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (stream->losses != UINT32_MAX) {
        ++stream->losses;
    }
    nx_arch_irq_restore(saved);
}
