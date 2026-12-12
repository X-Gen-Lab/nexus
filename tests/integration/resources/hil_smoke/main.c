/**
 * \file            main.c
 * \brief           Bare-metal heartbeat and binary loopback for station capture
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus/io/gpio.h"
#include "nexus/io/uart.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#if defined(NX_UART_REF_CONSOLE)
/* A failed withdrawal keeps the request and its payload until station reset. */
static nx_uart_tx_request_t request;
static uint8_t payload;
static bool transmitting;

/** \brief Service one bounded step. Reuse storage only after settlement. */
static nx_result_t echo_step(const nx_uart_port_t* uart) {
    size_t count = 0U;
    if (transmitting) {
        nx_uart_port_service(uart);
        nx_result_t result;
        nx_result_t observed =
            nx_request_result(&request.base, &result, &count);
        if (observed == NX_ERROR_BUSY) {
            return nx_request_state(&request.base) == NX_REQUEST_QUARANTINED
                       ? NX_ERROR_IO
                       : NX_SUCCESS;
        }
        if (observed != NX_SUCCESS || result != NX_SUCCESS || count != 1U) {
            return NX_ERROR_IO;
        }
        transmitting = false;
    }

    nx_uart_rx_event_t event;
    nx_result_t status = nx_uart_port_read_events(uart, &event, 1U, &count);
    if (status == NX_ERROR_EMPTY) {
        return NX_SUCCESS;
    }
    if (status != NX_SUCCESS || count != 1U || event.flags != 0U) {
        return NX_ERROR_IO;
    }
    payload = event.byte;
    nx_time_us_t deadline;
    status = nx_deadline_finite_after(nx_time_now_us(), 100000U, &deadline);
    if (status == NX_SUCCESS) {
        status = nx_uart_tx_prepare(&request, &payload, 1U, deadline);
    }
    if (status == NX_SUCCESS) {
        status = nx_uart_port_submit(uart, &request);
        transmitting = status == NX_SUCCESS;
    }
    return status;
}
#endif

/** \brief Observe the selected signals until reset or a diagnostic failure. */
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
#if defined(NX_UART_REF_CONSOLE)
    const nx_uart_port_t* uart = nx_factory_uart_ref(NX_UART_REF_CONSOLE);
    nx_request_initialize(&request.base);
#endif
#if defined(NX_GPIO_REF_STATUS)
    const nx_gpio_signal_t* led =
        nx_factory_gpio_signal_ref(NX_GPIO_REF_STATUS);
    bool on = false;
    nx_time_us_t next;
    if (nx_deadline_finite_after(nx_time_now_us(), 500000U, &next) !=
        NX_SUCCESS) {
        return 2;
    }
#endif
    for (;;) {
#if defined(NX_UART_REF_CONSOLE)
        if (echo_step(uart) != NX_SUCCESS) {
            return 3;
        }
#endif
#if defined(NX_GPIO_REF_STATUS)
        if (nx_deadline_expired(next, nx_time_now_us())) {
            on = !on;
            if (nx_gpio_signal_write(led, on) != NX_SUCCESS ||
                nx_deadline_finite_after(next, 500000U, &next) != NX_SUCCESS) {
                return 4;
            }
        }
#endif
    }
}
