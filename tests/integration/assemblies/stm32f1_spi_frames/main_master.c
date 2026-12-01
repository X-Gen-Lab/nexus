/**
 * \file            main_master.c
 * \brief           Link the SPI2 master and check wire completion.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static nx_spi_frames_request_t request;
static const uint16_t words[] = {0x1234U, 0x5678U};
static const uint8_t bytes[] = {0x12U, 0x34U};
static uint8_t received[2];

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
    const bool duplex = traits->word_bits == 8U;
    const void* tx = duplex ? (const void*)bytes : (const void*)words;
    void* rx = duplex ? received : NULL;
    nx_time_us_t deadline = 0U;
    nx_request_initialize(&request.base);
    if (nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline) !=
            NX_SUCCESS ||
        nx_spi_frames_prepare(port, &request, tx, rx, 2U, deadline) !=
            NX_SUCCESS ||
        nx_spi_frames_submit(port, &request) != NX_SUCCESS)
        return 2;

    while (nx_request_state(&request.base) != NX_REQUEST_SETTLED &&
           !nx_deadline_expired(deadline, nx_time_now_us()))
        nx_spi_frames_service(port);
    nx_spi_frames_service(port);

    nx_result_t result = NX_SUCCESS;
    size_t count = 0U;
    if (nx_request_result(&request.base, &result, &count) != NX_SUCCESS ||
        result != NX_SUCCESS || count != 2U)
        return 3;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 4;
}
