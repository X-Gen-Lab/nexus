/**
 * \file blocks.c
 * \brief Consume four independent opaque camera storage blocks
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/capture.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
#include <stdalign.h>
static alignas(4) uint8_t bytes[4][256];
static nx_stream_slot_t slots[4];
static nx_stream_t stream;
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_capture_port_t* camera = nx_factory_capture(NX_CAPTURE_ID_CAMERA);
    for (unsigned i = 0; i < 4; i++) {
        slots[i].data = bytes[i];
        slots[i].capacity = sizeof(bytes[i]);
    }
    nx_result_t r = nx_stream_initialize(&stream, slots, 4);
    nx_time_us_t end;
    if (r == NX_SUCCESS)
        r = nx_deadline_finite_after(nx_time_now_us(), 1000000, &end);
    if (r == NX_SUCCESS)
        r = nx_capture_port_start_blocks(camera, &stream);
    size_t received = 0;
    while (r == NX_SUCCESS && received < 4U) {
        nx_result_t service = nx_capture_port_service(camera);
        if (service != NX_SUCCESS && service != NX_ERROR_BUSY) {
            r = service;
            break;
        }
        nx_stream_block_t b;
        nx_result_t got = nx_stream_acquire(&stream, &b);
        if (got == NX_SUCCESS) {
            if (b.length != sizeof(bytes[0]))
                r = NX_ERROR_IO;
            else
                ++received;
            if (nx_stream_release(&stream, &b) != NX_SUCCESS)
                r = NX_ERROR_IO;
        } else if (got != NX_ERROR_EMPTY)
            r = got;
        if (nx_time_now_us() >= end)
            r = NX_ERROR_TIMEOUT;
    }
    nx_result_t stopped;
    do {
        stopped = nx_capture_port_stop(camera);
        if (stopped == NX_ERROR_BUSY)
            (void)nx_capture_port_recover(camera);
    } while (stopped == NX_ERROR_BUSY);
    if (stopped != NX_SUCCESS)
        return (int)stopped;
    do {
        stopped = nx_platform_stop();
    } while (stopped == NX_ERROR_BUSY);
    return (int)(stopped == NX_SUCCESS ? r : stopped);
}
