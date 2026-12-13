/**
 * \file            uart_ll.h
 * \brief           Host FIFO model with independent wire completion.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_UART_LL_H
#define NEXUS_TEST_ESP_UART_LL_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define UART_INTR_PARITY_ERR 4U
#define UART_INTR_FRAM_ERR   8U
#define UART_INTR_RXFIFO_OVF 16U
#define UART_INTR_BRK_DET    128U
#define UART_LL_INTR_MASK    0xffffU
typedef struct {
    bool idle;
    uint32_t available;
    uint32_t faults;
    uint32_t received;
    uint32_t sent;
    uint8_t data[16];
} uart_dev_t;
extern uart_dev_t g_uart;
#define UART_LL_GET_HW(port) (&g_uart)
void uart_ll_disable_intr_mask(uart_dev_t* hw, uint32_t bits);
void uart_ll_clr_intsts_mask(uart_dev_t* hw, uint32_t bits);
uint32_t uart_ll_get_intraw_mask(uart_dev_t* hw);
uint32_t uart_ll_get_txfifo_len(uart_dev_t* hw);
uint32_t uart_ll_get_rxfifo_len(uart_dev_t* hw);
bool uart_ll_is_tx_idle(uart_dev_t* hw);
void uart_ll_write_txfifo(uart_dev_t* hw, const uint8_t* bytes,
                          uint32_t length);
void uart_ll_read_rxfifo(uart_dev_t* hw, uint8_t* bytes, uint32_t length);
#ifdef __cplusplus
}
#endif
#endif
