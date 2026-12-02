/**
 * \file frames.c
 * \brief Consume three finite snapshots through a single reusable slot
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/capture.h"
#include "nexus_bindings.h"
#include "nexus_factory.h"
#include <stdalign.h>
static alignas(4) uint8_t image[64];
static nx_stream_slot_t slots[] = {{.data = image, .capacity = sizeof(image)}};
static nx_capture_frames_request_t request;
#ifndef NX_DCI_FIXTURE_JPEG
static nx_frame_stream_t framed;
#endif
static nx_stream_t stream;
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_capture_port_t* camera = nx_factory_capture(NX_CAPTURE_ID_CAMERA);
    nx_result_t r = nx_stream_initialize(&stream, slots, 1);
#ifndef NX_DCI_FIXTURE_JPEG
    nx_frame_plane_t plane = {0, 8, 8, 8};
    nx_frame_layout_t layout;
    if (r == NX_SUCCESS)
        r = nx_frame_layout_planar(&plane, 1, &layout);
    if (r == NX_SUCCESS)
        r = nx_frame_stream_initialize(&framed, &stream, &layout);
#endif
    nx_time_us_t end;
    nx_request_initialize(&request.base);
    if (r == NX_SUCCESS)
        r = nx_deadline_finite_after(nx_time_now_us(), 1000000U, &end);
    if (r == NX_SUCCESS)
        r = nx_request_prepare(&request.base, end);
    request.destination = &stream;
    request.frame_count = 3;
#ifndef NX_DCI_FIXTURE_JPEG
    request.raw_frame = &framed;
#endif
    request.storage_bytes = sizeof(image);
    if (r == NX_SUCCESS)
        r = nx_capture_port_start_frames(camera, &request);
    if (r == NX_SUCCESS) {
        size_t received = 0;
        do {
            (void)nx_capture_port_service(camera);
            nx_stream_block_t output;
            nx_result_t got = nx_stream_acquire(&stream, &output);
            if (got == NX_SUCCESS) {
                if (output.length && output.length <= sizeof(image) &&
                    !(output.length % 4U))
                    received++;
                if (nx_stream_release(&stream, &output) != NX_SUCCESS)
                    r = NX_ERROR_IO;
            } else if (got != NX_ERROR_EMPTY)
                r = got;
            if (r != NX_SUCCESS)
                (void)nx_capture_port_stop(camera);
            if (nx_request_state(&request.base) == NX_REQUEST_QUARANTINED)
                (void)nx_capture_port_recover(camera);
        } while (nx_request_state(&request.base) != NX_REQUEST_SETTLED);
        nx_result_t wire;
        size_t frames;
        if (nx_request_result(&request.base, &wire, &frames) != NX_SUCCESS ||
            frames != received)
            r = NX_ERROR_IO;
        else if (r == NX_SUCCESS)
            r = wire;
        if (r == NX_SUCCESS && frames != 3U)
            r = NX_ERROR_IO;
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
