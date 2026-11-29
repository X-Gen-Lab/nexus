/**
 * \file            spi_irq.c
 * \brief           Consume the F103RB finite SPI2 IRQ face through factory.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static const uint8_t command[] = {0x80U, 0x00U};
static uint8_t response[sizeof(command)];
static nx_spi_request_t request;

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_spi_endpoint_t* const endpoint =
        nx_factory_spi_device_ref(NX_SPI_DEVICE_REF_FIXTURE_SPI);
    const nx_spi_port_t* const port = nx_factory_spi_ref(NX_SPI_REF_SPI2);
    if (!nx_spi_endpoint_on_port(endpoint, port)) {
        return 2;
    }
    nx_request_initialize(&request.base);
    const nx_time_us_t deadline = nx_time_now_us() + 10000U;
    nx_result_t result = nx_spi_request_prepare(&request, command, response,
                                                sizeof(command), deadline);
    if (result == NX_SUCCESS) {
        result = nx_spi_endpoint_submit(endpoint, &request);
    }
    if (result == NX_SUCCESS) {
        /* Keep the static payload through hardware drain and any quarantine. */
        while (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
            nx_spi_port_service(port);
        }
        result = request.base.result;
    }
    return nx_platform_stop() == NX_SUCCESS && result == NX_SUCCESS ? 0 : 3;
}
