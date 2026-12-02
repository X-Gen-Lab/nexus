/**
 * \file            main.c
 * \brief           Fill and copy a strided SRAM image through the installed IPA
 * face \author          Nexus Team
 * face \version 1.0.0
 * face \date 2026-12-01
 * face \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/image.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static uint16_t image[8];
static uint16_t duplicate[8];
static nx_result_t execute(const nx_image_port_t* port,
                           nx_image_request_t* request,
                           const nx_image_operation_t* operation) {
    nx_time_us_t deadline;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline);
    if (result == NX_SUCCESS)
        result = nx_image_prepare(request, operation, deadline);
    if (result == NX_SUCCESS)
        result = nx_image_port_submit(port, request);
    if (result != NX_SUCCESS)
        return result;
    for (;;) {
        (void)nx_image_port_service(port);
        if (nx_request_state(&request->base) == NX_REQUEST_SETTLED)
            break;
        if (nx_request_state(&request->base) == NX_REQUEST_QUARANTINED)
            return NX_ERROR_IO;
    }
    size_t bytes = 0U;
    if (nx_request_result(&request->base, &result, &bytes) != NX_SUCCESS)
        return NX_ERROR_IO;
    return result == NX_SUCCESS && bytes != 12U ? NX_ERROR_IO : result;
}
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    static nx_image_request_t request;
    nx_request_initialize(&request.base);
    const nx_image_port_t* port = nx_factory_image_ref(NX_IMAGE_REF_PIXELS);
    nx_image_operation_t job = {
        .kind = NX_IMAGE_FILL,
        .destination = {image, sizeof(image), 8U, NX_IMAGE_RGB565},
        .width = 3U,
        .height = 2U,
        .fill_value = 0x1234U};
    nx_result_t result = execute(port, &request, &job);
    if (result == NX_SUCCESS) {
        job.kind = NX_IMAGE_COPY;
        job.foreground =
            (nx_image_source_t){image, sizeof(image), 8U, NX_IMAGE_RGB565};
        job.destination.data = duplicate;
        job.fill_value = 0U;
        result = execute(port, &request, &job);
    }
    const nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS &&
                   duplicate[0] == 0x1234U && duplicate[6] == 0x1234U &&
                   duplicate[3] == 0U && duplicate[7] == 0U
               ? 0
               : 2;
}
