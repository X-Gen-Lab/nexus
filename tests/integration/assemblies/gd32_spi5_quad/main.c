/**
 * \file main.c
 * \brief Exercise complete single/quad transmit and receive transactions.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_spi_multiline_port_t* port =
        nx_factory_spi_multiline_ref(NX_SPI_MULTILINE_REF_PEER);
    const uint8_t header[] = {0x6b, 0x00, 0x01, 0x02}, dummy = 0xff;
    uint8_t response[3];
    const nx_spi_segment_t read[] = {{header, NULL, sizeof(header), 0},
                                     {&dummy, NULL, 1, 0},
                                     {NULL, response, sizeof(response), 0xff}};
    const uint8_t read_lanes[] = {1, 1, 4};
    size_t complete = 0;
    nx_result_t result = nx_spi_multiline_transfer(
        port, read, read_lanes, 3, nx_time_now_us() + 2000U, &complete);
    if (result == NX_SUCCESS && complete == 8U) {
        const uint8_t command[] = {0x32, 0x00, 0x01, 0x02};
        const nx_spi_segment_t write[] = {
            {command, NULL, sizeof(command), 0},
            {response, NULL, sizeof(response), 0}};
        const uint8_t write_lanes[] = {1, 4};
        result = nx_spi_multiline_transfer(port, write, write_lanes, 2,
                                           nx_time_now_us() + 2000U, &complete);
    }
    const nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && complete == 7U && stopped == NX_SUCCESS ? 0
                                                                           : 2;
}
