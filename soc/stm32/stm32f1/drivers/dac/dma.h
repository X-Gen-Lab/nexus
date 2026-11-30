/**
 * \file            dma.h
 * \brief           Private F103ZE DAC1 finite TIM6-triggered DMA owner
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_DAC_DMA_H
#define NX_STM32F1_DAC_DMA_H

#include "drivers/dac/timed.h"
#include "nexus/io/dac_tx.h"
#include "nexus/io/dma.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const nx_dma_memory_region_t* regions;
    uint8_t region_count;
    uint16_t idle;
    bool buffered;
    uint8_t priority;
} nx_stm32f1_dac_dma_config_t;

typedef struct {
    nx_stm32f1_dac_timed_t output;
    const nx_stm32f1_dac_dma_config_t* config;
    nx_dac_tx_request_t* request;
    nx_time_us_t check_at;
    nx_time_us_t drain_deadline;
    size_t transferred;
    uint32_t dma_events;
    nx_result_t terminal;
    uint16_t reload;
    uint16_t last_code;
    uint8_t phase;
    uint8_t saved_priority;
    uint8_t restart;
    bool count_live;
    bool vector_owned;
    bool dma_gate_added;
} nx_stm32f1_dac_dma_t;

extern const nx_dac_ops_t nx_stm32f1_dac_dma_ops;
extern const nx_dac_tx_ops_t nx_stm32f1_dac_dma_tx_ops;

/** \brief Acquire the exact output, timer and DMA lane in privileged Thread. */
nx_result_t
nx_stm32f1_dac_dma_prepare(nx_stm32f1_dac_dma_t* state,
                           const nx_stm32f1_dac_dma_config_t* config);
/** \brief Restore the vector, clock and pad receipts after the request joins.
 */
nx_result_t nx_stm32f1_dac_dma_close(nx_stm32f1_dac_dma_t* state);
/** \brief Latch lane events and gate the endpoint without accessing the borrow.
 */
void nx_stm32f1_dac_dma_irq(nx_stm32f1_dac_dma_t* state);

#ifdef __cplusplus
}
#endif
#endif
