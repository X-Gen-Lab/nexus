/**
 * \file            uart_periph.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_HAL_UART_PERIPH_H
#define NEXUS_TEST_HAL_UART_PERIPH_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SOC_UART_PERIPH_SIGNAL_TX    7
#define SOC_UART_PERIPH_SIGNAL_RX    8
#define UART_PERIPH_SIGNAL(idx, pin) (pin)
#ifdef __cplusplus
}
#endif
#endif
