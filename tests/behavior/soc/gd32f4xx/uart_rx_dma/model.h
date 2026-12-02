/**
 * \file            model.h
 * \brief           Host status and data read sequencing for USART0
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_UART_RX_DMA_MODEL_H
#define NEXUS_GD32_UART_RX_DMA_MODEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t nx_gd32_uart_rx_test_status(void);
uint16_t nx_gd32_uart_rx_test_data(void);
#ifdef __cplusplus
}
#endif
#define NX_GD_UART_RX_STATUS()  nx_gd32_uart_rx_test_status()
#define NX_GD_UART_RX_DATA()    nx_gd32_uart_rx_test_data()
#define NX_GD_UART_RX_RAM_BEGIN ((uintptr_t)0x20000000U)
#define NX_GD_UART_RX_RAM_END   ((uintptr_t)0x20001000U)
#endif
