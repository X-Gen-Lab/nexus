/**
 * \file            dma_write.c
 * \brief           Link the exact F103RB typed finite I2C DMA writer.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint8_t payload[] = {0x20U, 0x42U};
static nx_i2c_request_t request;
static nx_i2c_message_t write;

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_i2c_port_t* bus = nx_factory_i2c_ref(NX_I2C_REF_I2C1);
    const nx_i2c_endpoint_t* endpoint =
        nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_WRITER);
    if (!nx_i2c_endpoint_on_port(endpoint, bus))
        return 2;
    nx_request_initialize(&request.base);
    write = nx_i2c_message_write(payload, sizeof(payload));
    nx_time_us_t deadline;
    nx_result_t status =
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline);
    if (status == NX_SUCCESS)
        status = nx_i2c_request_prepare(&request, &write, 1U, deadline);
    if (status == NX_SUCCESS)
        status = nx_i2c_endpoint_submit(endpoint, &request);
    if (status != NX_SUCCESS)
        return nx_platform_stop() == NX_SUCCESS ? 3 : 4;

    nx_request_state_t state;
    do {
        nx_i2c_port_service(bus);
        state = nx_request_state(&request.base);
    } while (state == NX_REQUEST_ACTIVE || state == NX_REQUEST_DRAINING);

    size_t bytes = 0U;
    const nx_result_t observed =
        nx_request_result(&request.base, &status, &bytes);
    if (nx_platform_stop() != NX_SUCCESS)
        return 4;
    return observed == NX_SUCCESS && status == NX_SUCCESS &&
                   bytes == sizeof(payload)
               ? 0
               : 3;
}
