/**
 * \file            instance.h
 * \brief           Private F103 advanced timer update DMA sequence owner.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_TIMER_SEQUENCE_INSTANCE_H
#define NEXUS_STM32F1_TIMER_SEQUENCE_INSTANCE_H

#include "drivers/gpio/instance.h"
#include "nexus/io/timer_sequence.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    nx_stm32f1_pads_t pads;
    const nx_dma_memory_region_t* regions;
    nx_timer_sequence_request_t* active;
    nx_time_us_t observed_at;
    size_t region_count;
    uint32_t period;
    uint32_t budget;
    volatile uint32_t events;
    nx_result_t result;
    uint16_t items;
    uint8_t effects;
    uint8_t saved_priority;
    uint8_t tail;
    bool history_lost;
} nx_stm32f1_timer_sequence_t;

/** \brief Acquire the selected timer, CH1 pad and DMA lane in Thread mode. */
nx_result_t nx_stm32f1_timer_sequence_prepare(
    nx_stm32f1_timer_sequence_t* state, const nx_dma_memory_region_t* regions,
    size_t region_count, uint32_t period, uint32_t budget, uint32_t priority);

/** \brief Join hardware and the request before releasing cold effects. */
nx_result_t nx_stm32f1_timer_sequence_close(nx_stm32f1_timer_sequence_t* state);

/** \brief Record only this lane's DMA terminal flags. */
void nx_stm32f1_timer_sequence_dma_irq(nx_stm32f1_timer_sequence_t* state);

extern const nx_timer_sequence_ops_t nx_stm32f1_timer_sequence_ops;

#ifdef __cplusplus
}
#endif
#endif
