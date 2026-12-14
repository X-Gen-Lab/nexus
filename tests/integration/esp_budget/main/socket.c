/**
 * \file            socket.c
 * \brief           Socket byte-stream adapter with an invalid descriptor.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/esp/socket.h"

static volatile nx_result_t result;

/** \brief Force socket view retention without sending external data. */
void app_main(void) {
    int fd = -1;
    uint8_t data;
    size_t count;
    nx_byte_stream_t stream = nx_esp_socket_stream(&fd);
    result = stream.ops->read(stream.context, &data, 1, &count,
                              nx_deadline_after(nx_time_now_us(), 1000));
}
