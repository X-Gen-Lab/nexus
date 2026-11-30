/**
 * \file            main.c
 * \brief           Link the fixed SPI2 target and exercise idle cancellation.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static nx_spi_frames_request_t request;
static uint8_t byte;
static uint16_t word;

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_spi_frames_port_t* port =
        nx_factory_spi_frames_ref(NX_SPI_FRAMES_REF_SPI2);
    const nx_spi_traits_t* traits =
        nx_factory_spi_frames_traits(NX_SPI_FRAMES_ID_SPI2);
    if (port == NULL || traits == NULL)
        return 2;
    nx_request_initialize(&request.base);
    void* rx = traits->word_bits == 16U ? (void*)&word : (void*)&byte;
    nx_time_us_t deadline = 0U;
    if (nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline) !=
            NX_SUCCESS ||
        nx_spi_frames_prepare(port, &request, NULL, rx, 1U, deadline) !=
            NX_SUCCESS ||
        nx_spi_frames_submit(port, &request) != NX_SUCCESS ||
        nx_spi_frames_cancel(port, &request) != NX_SUCCESS)
        return 3;
    nx_spi_frames_service(port);
    nx_result_t result = NX_SUCCESS;
    size_t count = 0U;
    if (nx_request_result(&request.base, &result, &count) != NX_SUCCESS ||
        result != NX_ERROR_CANCELLED || count != 0U)
        return 4;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 5;
}
