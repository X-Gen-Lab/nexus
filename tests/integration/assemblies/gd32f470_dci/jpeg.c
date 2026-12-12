/**
 * \file jpeg.c
 * \brief Consume the padded DMA word prefix of one externally compressed frame
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/capture.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
#include <stdalign.h>
static alignas(4) uint8_t image[4096];
static nx_stream_slot_t slots[] = {{.data = image, .capacity = sizeof(image)}};
static nx_capture_request_t request;
static nx_stream_t stream;
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_capture_port_t* camera = nx_factory_capture(NX_CAPTURE_ID_CAMERA);
    nx_result_t r = nx_stream_initialize(&stream, slots, 1);
    nx_time_us_t end;
    nx_request_initialize(&request.base);
    if (r == NX_SUCCESS)
        r = nx_deadline_finite_after(nx_time_now_us(), 1000000U, &end);
    if (r == NX_SUCCESS)
        r = nx_request_prepare(&request.base, end);
    request.destination = &stream;
    request.raw_frame = NULL;
    request.storage_bytes = sizeof(image);
    if (r == NX_SUCCESS)
        r = nx_capture_port_snapshot(camera, &request);
    if (r == NX_SUCCESS) {
        while (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
            (void)nx_capture_port_service(camera);
            if (nx_request_state(&request.base) == NX_REQUEST_QUARANTINED)
                (void)nx_capture_port_recover(camera);
        }
        size_t n = 0;
        nx_result_t wire;
        r = nx_request_result(&request.base, &wire, &n);
        if (r == NX_SUCCESS)
            r = wire;
        if (r == NX_SUCCESS && (!n || n > sizeof(image) || n % 4U))
            r = NX_ERROR_IO;
        if (r == NX_SUCCESS) {
            nx_stream_block_t block;
            r = nx_stream_acquire(&stream, &block);
            if (r == NX_SUCCESS) {
                size_t length = block.length;
                r = nx_stream_release(&stream, &block);
                if (length != n)
                    r = NX_ERROR_IO;
            }
        }
    }
    nx_result_t closed;
    do {
        closed = nx_capture_port_stop(camera);
    } while (closed == NX_ERROR_BUSY);
    if (closed != NX_SUCCESS)
        return (int)closed;
    do {
        closed = nx_platform_stop();
    } while (closed == NX_ERROR_BUSY);
    return (int)(closed == NX_SUCCESS ? r : closed);
}
