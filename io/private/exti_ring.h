/**
 * \file            exti_ring.h
 * \brief           Private EXTI queue for one EXTI producer and one reader.
 * \author          Nexus Team
 */
#ifndef NEXUS_IO_EXTI_RING_H
#define NEXUS_IO_EXTI_RING_H
#include "nexus/arch/arch.h"
#include "nexus/io/exti.h"

typedef struct {
    uint16_t head;
    uint16_t count;
    bool loss;
} nx_exti_ring_t;
#ifndef __cplusplus
/** \brief Admit the next IRQ fact, or latch a loss after older entries. */
static inline bool nx_exti_ring_can_push(nx_exti_ring_t* ring,
                                         size_t capacity) {
    if (ring->count == capacity || ring->loss) {
        ring->loss = true;
        return false;
    }
    return true;
}

/** \brief Publish one admitted coalesced observation. */
static inline void nx_exti_ring_push(nx_exti_ring_t* ring,
                                     nx_exti_event_t* storage, size_t capacity,
                                     nx_exti_edge_t edge) {
    size_t tail = (size_t)ring->head + ring->count;
    if (tail >= capacity)
        tail -= capacity;
    storage[tail] = (nx_exti_event_t){
        .timestamp_us = nx_time_now_us(),
        .flags = NX_EXTI_EVENT_COALESCED,
        .edge = edge,
    };
    ++ring->count;
}

/** \brief Copy stable facts before exposing the overflow boundary. */
static inline nx_result_t nx_exti_ring_read(nx_exti_ring_t* ring,
                                            const nx_exti_event_t* storage,
                                            size_t capacity,
                                            nx_exti_event_t* output,
                                            size_t limit, size_t* count) {
    size_t copied = 0U;
    while (copied < limit) {
        const nx_arch_irq_state_t saved = nx_arch_irq_save();
        if (ring->count == 0U) {
            const bool lost = ring->loss;
            ring->loss = false;
            nx_arch_irq_restore(saved);
            if (lost) {
                output[copied++] = (nx_exti_event_t){
                    .timestamp_us = nx_time_now_us(),
                    .flags = NX_EXTI_EVENT_LOSS,
                };
            }
            break;
        }
        const nx_exti_event_t event = storage[ring->head];
        if (++ring->head == capacity)
            ring->head = 0U;
        --ring->count;
        nx_arch_irq_restore(saved);
        output[copied++] = event;
    }
    *count = copied;
    return copied == 0U ? NX_ERROR_EMPTY : NX_SUCCESS;
}
#endif
#endif
