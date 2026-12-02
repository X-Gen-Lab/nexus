/**
 * \file            main.c
 * \brief           Start and withdraw the exact GD32F470 UART RX DMA face
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint8_t rx[32];

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_uart_port_t* receiver = nx_factory_uart_ref(NX_UART_REF_RECEIVER);
    nx_stream_t stream;
    nx_stream_slot_t slot = {.data = rx, .capacity = sizeof(rx)};
    if (nx_stream_initialize(&stream, &slot, 1U) != NX_SUCCESS ||
        nx_uart_port_rx_start(receiver, &stream) != NX_SUCCESS)
        return 2;
    /* Returning while either hardware or a consumer owns this block would
     * end the stream object's lifetime. Keep the single receiver executor. */
    nx_result_t stopped;
    do {
        stopped = nx_uart_port_rx_stop(receiver);
    } while (stopped == NX_ERROR_BUSY);
    return stopped == NX_SUCCESS && nx_platform_stop() == NX_SUCCESS ? 0 : 3;
}
