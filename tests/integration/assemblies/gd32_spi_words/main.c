/**
 * \file main.c
 * \brief Select SPI0 and SPI1 and exchange numeric 8/16-bit frames.
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_spi_transaction_endpoint_t* reader =
        nx_factory_spi_transaction_device_ref(
            NX_SPI_TRANSACTION_DEVICE_REF_READER);
    const nx_spi_transaction_endpoint_t* writer =
        nx_factory_spi_transaction_device_ref(
            NX_SPI_TRANSACTION_DEVICE_REF_WRITER);
    const uint8_t command = 0x95;
    uint8_t reply[2];
    const nx_spi_segment_t read[] = {{&command, NULL, 1, 0},
                                     {NULL, reply, 2, 0xff}};
    const uint16_t send[] = {0x8001U, 0x1234U};
    uint16_t input[2];
    const nx_spi_segment_t exchange = {send, input, 2, 0xffff};
    size_t done = 0;
    nx_result_t r = nx_spi_transaction_transfer(
        reader, read, 2, 8, nx_time_now_us() + 2000U, &done);
    if (r == NX_SUCCESS && done == 3)
        r = nx_spi_transaction_transfer(writer, &exchange, 1, 16,
                                        nx_time_now_us() + 2000U, &done);
    if (r != NX_SUCCESS) {
        (void)nx_spi_port_recover(nx_factory_spi_ref(NX_SPI_REF_FIRST));
        (void)nx_spi_port_recover(nx_factory_spi_ref(NX_SPI_REF_SECOND));
    }
    const nx_result_t close = nx_platform_stop();
    return r == NX_SUCCESS && done == 2 && close == NX_SUCCESS ? 0 : 2;
}
