/**
 * \file            dma_rx.h
 * \brief           GD32 USART0 reception into finite caller-provided blocks
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_UART_DMA_RX_H
#define NEXUS_GD32_UART_DMA_RX_H

#include "nexus/io/dma.h"
#include "nexus/io/uart.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const nx_dma_memory_region_t* regions;
    size_t region_count;
    uint32_t baud;
    uint8_t priority;
} nx_gd32_uart_rx_dma_config_t;

typedef struct {
    const nx_gd32_uart_rx_dma_config_t* config;
    nx_stream_t* stream;
    nx_stream_fill_t fill;
    size_t length;
    uint8_t uart_priority;
    uint8_t dma_priority;
    uint8_t phase;
    uint8_t boundary;
    bool open;
    bool verified;
    bool fault;
    bool full;
    bool gap;
    bool history_lost;
} nx_gd32_uart_rx_dma_t;

extern const nx_uart_ops_t nx_gd32_uart_rx_dma_ops;
nx_result_t
nx_gd32_uart_rx_dma_admit(nx_gd32_uart_rx_dma_t* state,
                          const nx_gd32_uart_rx_dma_config_t* config);
nx_result_t
nx_gd32_uart_rx_dma_prepare(nx_gd32_uart_rx_dma_t* state,
                            const nx_gd32_uart_rx_dma_config_t* config);
nx_result_t nx_gd32_uart_rx_dma_close(nx_gd32_uart_rx_dma_t* state);
void nx_gd32_uart_rx_dma_irq(nx_gd32_uart_rx_dma_t* state);

#ifdef __cplusplus
}
#endif
#endif
