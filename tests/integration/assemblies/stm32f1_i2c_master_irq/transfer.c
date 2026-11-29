/**
 * \file            transfer.c
 * \brief           Link packet PEC over the F103RB IRQ I2C master.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_smbus_factory.h"

static const uint8_t command = 0x10U;
static uint8_t wire[2];
static nx_smbus_t owner;
static nx_smbus_request_t request;

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_smbus_binding_t* const sensor =
        nx_factory_smbus_binding_ref(NX_I2C_DEVICE_REF_SENSOR);
    if (sensor == NULL ||
        nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_EXTENDED) == NULL ||
        nx_factory_smbus_binding_ref(NX_I2C_DEVICE_REF_EXTENDED) != NULL ||
        nx_smbus_initialize(&owner, sensor) != NX_SUCCESS) {
        return 2;
    }

    nx_request_initialize(&request.base);
    nx_time_us_t deadline = 0U;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline);
    if (result == NX_SUCCESS) {
        result = nx_smbus_prepare(
            &owner, &request, (nx_smbus_tx_t){&command, 1U, NULL},
            (nx_smbus_rx_t){wire, 1U, sizeof(wire)}, deadline);
    }
    if (result == NX_SUCCESS) {
        result = nx_smbus_submit(&owner, &request);
    }
    if (result == NX_SUCCESS) {
        /* The static owner and wire buffer survive any quarantine. */
        while (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
            (void)nx_smbus_service(&owner);
        }
        result = request.base.result;
    }
    if (nx_smbus_stop(&owner) != NX_SUCCESS ||
        nx_platform_stop() != NX_SUCCESS) {
        return 3;
    }
    return result == NX_SUCCESS ? 0 : 4;
}
