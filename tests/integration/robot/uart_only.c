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

/* The host fault test gives this entry a separate C symbol. */
int main(void);

/** \brief Preserve the primary outcome after an acknowledged withdrawal. */
static int finish(int status) {
    nx_result_t stopped = nx_platform_stop();
    if (stopped == NX_ERROR_BUSY) {
        stopped = nx_platform_stop();
    }
    return stopped == NX_SUCCESS ? status : 3;
}

/** \brief Consume a real factory-bound port without a GPIO dependency. */
int main(void) {
    nx_platform_diagnostic_t diagnostic = {0};
    nx_platform_start_result_t start = nx_platform_start_diagnosed(&diagnostic);
    if (start.primary != NX_SUCCESS) {
        if (diagnostic.phase != NX_PLATFORM_PHASE_NONE &&
            diagnostic.phase != NX_PLATFORM_PHASE_CONTEXT &&
            (start.cleanup != NX_SUCCESS || start.remaining_effects != 0U)) {
            return finish(1);
        }
        return 1;
    }
    const nx_uart_port_t* port = nx_factory_uart_ref(NX_UART_REF_CONSOLE);
    nx_uart_rx_event_t event;
    size_t count = 0;
    nx_result_t result = nx_uart_port_read_events(port, &event, 1U, &count);
    return finish(result == NX_SUCCESS || result == NX_ERROR_EMPTY ? 0 : 2);
}
