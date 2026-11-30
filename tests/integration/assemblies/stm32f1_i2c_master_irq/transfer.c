/**
 * \file            transfer.c
 * \brief           Link packet PEC and a ten-bit combined IRQ transaction.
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
static uint8_t extended_wire[3];
static nx_i2c_message_t extended_messages[2];
static nx_i2c_request_t extended_request;

static nx_result_t transfer_extended(const nx_i2c_port_t* bus,
                                     const nx_i2c_endpoint_t* endpoint) {
    nx_request_initialize(&extended_request.base);
    extended_messages[0] = nx_i2c_message_write(&command, 1U);
    extended_messages[1] =
        nx_i2c_message_read(extended_wire, sizeof(extended_wire));
    nx_time_us_t deadline = 0U;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline);
    if (result == NX_SUCCESS) {
        result = nx_i2c_request_prepare(&extended_request, extended_messages,
                                        2U, deadline);
    }
    if (result == NX_SUCCESS) {
        result = nx_i2c_endpoint_submit(endpoint, &extended_request);
    }
    if (result != NX_SUCCESS) {
        return result;
    }
    nx_request_state_t state;
    do {
        nx_i2c_port_service(bus);
        state = nx_request_state(&extended_request.base);
    } while (state == NX_REQUEST_ACTIVE || state == NX_REQUEST_DRAINING);
    return state == NX_REQUEST_SETTLED ? extended_request.base.result
                                       : NX_ERROR_BUSY;
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_smbus_binding_t* const sensor =
        nx_factory_smbus_binding_ref(NX_I2C_DEVICE_REF_SENSOR);
    const nx_i2c_port_t* const bus = nx_factory_i2c_ref(NX_I2C_REF_I2C1);
    const nx_i2c_endpoint_t* const extended =
        nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_EXTENDED);
    if (sensor == NULL || !nx_i2c_endpoint_on_port(extended, bus) ||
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
    if (result == NX_SUCCESS) {
        result = transfer_extended(bus, extended);
    }
    if (nx_smbus_stop(&owner) != NX_SUCCESS ||
        nx_platform_stop() != NX_SUCCESS) {
        return 3;
    }
    return result == NX_SUCCESS ? 0 : 4;
}
