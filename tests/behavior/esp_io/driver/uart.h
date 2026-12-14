/**
 * \file            uart.h
 * \brief           Host model of IDF UART setup and routing.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_UART_H
#define NEXUS_TEST_ESP_UART_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
#define UART_NUM_1                  1
#define UART_PIN_NO_CHANGE          (-1)
#define UART_DATA_8_BITS            3
#define UART_PARITY_DISABLE         0
#define UART_STOP_BITS_1            1
#define UART_HW_FLOWCTRL_DISABLE    0
#define UART_SCLK_DEFAULT           1
#define CONFIG_ESP_CONSOLE_UART_NUM 0
typedef struct {
    int baud_rate;
    int data_bits;
    int parity;
    int stop_bits;
    int flow_ctrl;
    int source_clk;
} uart_config_t;
bool uart_is_driver_installed(int port);
int uart_param_config(int port, const uart_config_t* config);
int uart_set_pin(int port, int tx, int rx, int rts, int cts);
#ifdef __cplusplus
}
#endif
#endif
