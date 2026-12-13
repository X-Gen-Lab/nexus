/**
 * \file            uart_only.c
 * \brief           Minimal event receiver for the UART-only closure control
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/uart.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/** \brief Consume a real factory-bound port without a GPIO dependency. */
int main(void) {
    if (nx_platform_start().primary != NX_SUCCESS) {
        return 1;
    }
    const nx_uart_port_t* port = nx_factory_uart_ref(NX_UART_REF_CONSOLE);
    nx_uart_rx_event_t event;
    size_t count = 0;
    nx_result_t result = nx_uart_port_read_events(port, &event, 1U, &count);
    nx_result_t stopped = nx_platform_stop();
    return stopped == NX_SUCCESS &&
                   (result == NX_SUCCESS || result == NX_ERROR_EMPTY)
               ? 0
               : 2;
}
