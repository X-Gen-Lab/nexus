/**
 * \file            poll.h
 * \brief           Private unbuffered STM32F103 USART2 polling owner.
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_UART_POLL_H
#define NX_STM32F1_UART_POLL_H

#include "drivers/gpio/instance.h"
#include "nexus/io/uart.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One task owns this state and all request progress. */
typedef struct {
    nx_stm32f1_pads_t pads;
    nx_uart_tx_request_t* active;
    nx_time_us_t drain_deadline;
    uint32_t drain_us;
    size_t sent;
    nx_result_t terminal;
    uint8_t effects;
} nx_stm32f1_uart_poll_t;

extern const nx_uart_ops_t nx_stm32f1_uart_poll_ops;

/** \brief Start the fixed 8N1 route; failed partial prepare requires close. */
nx_result_t nx_stm32f1_uart_poll_prepare(nx_stm32f1_uart_poll_t* state,
                                         uint32_t clock_hz, uint32_t baud);

/** \brief Return the pads and gates only after proving line retirement. */
nx_result_t nx_stm32f1_uart_poll_close(nx_stm32f1_uart_poll_t* state);

#ifdef __cplusplus
}
#endif
#endif /* NX_STM32F1_UART_POLL_H */
