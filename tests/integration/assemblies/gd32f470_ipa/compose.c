/**
 * \file            compose.c
 * \brief           Convert and composite internal SRAM pixels through the
 * factory \author          Nexus Team
 * factory \version 1.0.0
 * factory \date 2026-12-01
 * factory \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/image.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint16_t foreground565 = 0xf800U;
static uint32_t foreground, background = 0xff0000ffU, output;
static nx_image_request_t request;
static nx_result_t run(const nx_image_port_t* port,
                       const nx_image_operation_t* job) {
    nx_time_us_t end;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 1000U, &end);
    if (result == NX_SUCCESS)
        result = nx_image_prepare(&request, job, end);
    if (result == NX_SUCCESS)
        result = nx_image_port_submit(port, &request);
    if (result != NX_SUCCESS)
        return result;
    while (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
        (void)nx_image_port_service(port);
        if (nx_request_state(&request.base) == NX_REQUEST_QUARANTINED)
            return NX_ERROR_IO;
    }
    size_t count = 0;
    if (nx_request_result(&request.base, &result, &count) != NX_SUCCESS)
        return NX_ERROR_IO;
    return result == NX_SUCCESS && count != sizeof(output) ? NX_ERROR_IO
                                                           : result;
}
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_image_port_t* port = nx_factory_image_ref(NX_IMAGE_REF_PIXELS);
    nx_request_initialize(&request.base);
    nx_image_operation_t job = {
        .kind = NX_IMAGE_CONVERT,
        .width = 1,
        .height = 1,
        .foreground = {&foreground565, 2, 2, NX_IMAGE_RGB565},
        .destination = {&foreground, 4, 4, NX_IMAGE_ARGB8888}};
    nx_result_t result = run(port, &job);
    if (result == NX_SUCCESS && foreground == 0xffff0000U) {
        job.kind = NX_IMAGE_BLEND;
        job.foreground =
            (nx_image_source_t){&foreground, 4, 4, NX_IMAGE_ARGB8888};
        job.background =
            (nx_image_source_t){&background, 4, 4, NX_IMAGE_ARGB8888};
        job.destination.data = &output;
        job.foreground_alpha = 128U;
        job.background_alpha = 255U;
        job.foreground_alpha_mode = NX_IMAGE_ALPHA_REPLACE;
        job.background_alpha_mode = NX_IMAGE_ALPHA_REPLACE;
        result = run(port, &job);
    }
    nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS &&
                   output == 0xff80007fU
               ? 0
               : 2;
}
