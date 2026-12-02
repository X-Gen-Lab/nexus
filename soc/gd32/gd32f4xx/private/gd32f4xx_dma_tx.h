/**
 * \file            gd32f4xx_dma_tx.h
 * \brief           GD32F470 USART0 finite TX DMA and IRQ receive
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F4XX_DMA_TX_H
#define NX_GD32F4XX_DMA_TX_H
#include "gd32f4xx_provider.h"
#include "nexus/io/dma.h"

typedef struct {
    nx_gd32_uart_config_t uart;
    const nx_dma_memory_region_t* regions;
    size_t region_count;
} nx_gd32_uart_dma_config_t;

typedef struct {
    nx_gd32_uart_state_t uart;
    const nx_gd32_uart_dma_config_t* config;
    nx_time_us_t drain_deadline;
    uintptr_t last_settled_address;
    uint8_t saved_priority;
    bool owns_vector;
    bool memory_complete;
    bool ownership_lost;
} nx_gd32_uart_dma_state_t;

#ifdef __cplusplus
extern "C" {
#endif
extern const nx_uart_ops_t nx_gd32_uart_dma_ops;
/** \brief Validate the exact USART, DMA lane, IRQ and cold storage before
 * acquisition. */
nx_result_t nx_gd32_uart_dma_admit(nx_gd32_uart_dma_state_t* state,
                                   const nx_gd32_uart_dma_config_t* config);
/** \brief Configure the IRQ receive owner and acquire DMA1 channel 7. */
nx_result_t nx_gd32_uart_dma_prepare(nx_gd32_uart_dma_state_t* state,
                                     const nx_gd32_uart_dma_config_t* config);
/** \brief Return BUSY while a memory reader or transmitter still owns a
 * request. */
nx_result_t nx_gd32_uart_dma_close(nx_gd32_uart_dma_state_t* state);
/** \brief Check the descriptor and payload against the selected DMA-visible
 * regions. */
nx_result_t nx_gd32_uart_dma_validate(void* context,
                                      const nx_uart_tx_request_t* request);
/** \brief Capture channel 7 error or completion status without settling in the
 * ISR. */
void nx_gd32_uart_dma_irq(nx_gd32_uart_dma_state_t* state);
/** \brief Retain received event records and observe the independent USART TC
 * flag. */
void nx_gd32_uart_dma_usart_irq(nx_gd32_uart_dma_state_t* state);
#ifdef __cplusplus
}
#endif
#endif
