/**
 * \file            l8.c
 * \brief           Convert SRAM indices using a flash-resident palette
 * \author          Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/soc/gd32_ipa_l8.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static const uint32_t colors[256] = {[1] = 0xff112233U, [255] = 0x80123456U};
static uint8_t indices[3] = {255U, 1U, 0U};
static uint32_t pixels[4];
static nx_request_t completion;
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_image_port_t* port = nx_factory_image_ref(NX_IMAGE_REF_PIXELS);
    nx_request_initialize(&completion);
    const nx_gd32_ipa_l8_t job = {
        .indices = indices,
        .index_capacity = sizeof(indices),
        .index_stride_bytes = 3,
        .palette = colors,
        .palette_entries = 256,
        .destination = {pixels, sizeof(pixels), 16, NX_IMAGE_ARGB8888},
        .width = 3,
        .height = 1};
    nx_time_us_t deadline;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline);
    if (result == NX_SUCCESS)
        result = nx_gd32_ipa_l8_submit(port, &completion, &job, deadline);
    if (result == NX_SUCCESS) {
        while (nx_request_state(&completion) != NX_REQUEST_SETTLED) {
            (void)nx_image_port_service(port);
            if (nx_request_state(&completion) == NX_REQUEST_QUARANTINED)
                break;
        }
        size_t bytes = 0;
        if (nx_request_result(&completion, &result, &bytes) != NX_SUCCESS ||
            bytes != 12U)
            result = NX_ERROR_IO;
    }
    const nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS &&
                   pixels[0] == colors[255] && pixels[1] == colors[1] &&
                   pixels[2] == 0U && pixels[3] == 0U
               ? 0
               : 2;
}
