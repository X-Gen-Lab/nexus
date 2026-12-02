/**
 * \file            main.c
 * \brief           Consume an F470 SPI0 DMA endpoint and service its owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/spi.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint8_t tx[] = {1U, 3U, 5U, 7U};
static uint8_t rx[sizeof(tx)];
static nx_spi_request_t request;

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_spi_port_t* owner = nx_factory_spi_ref(NX_SPI_REF_BUS);
    const nx_spi_endpoint_t* endpoint =
        nx_factory_spi_device_ref(NX_SPI_DEVICE_REF_PEER);
    nx_request_initialize(&request.base);
    const nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 10000U);
    if (nx_spi_request_prepare(&request, tx, rx, sizeof(tx), deadline) !=
            NX_SUCCESS ||
        nx_spi_endpoint_submit(endpoint, &request) != NX_SUCCESS)
        return 2;
    for (unsigned pass = 0U; pass < 5000U; ++pass) {
        nx_spi_port_service(owner);
        if (nx_request_state(&request.base) == NX_REQUEST_SETTLED) {
            nx_result_t result;
            size_t transferred;
            if (nx_request_result(&request.base, &result, &transferred) !=
                    NX_SUCCESS ||
                result != NX_SUCCESS || transferred != sizeof(tx))
                return 3;
            return nx_platform_stop() == NX_SUCCESS ? 0 : 4;
        }
    }
    (void)nx_spi_port_stop(owner);
    return 5;
}
