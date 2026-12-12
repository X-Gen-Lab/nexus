/**
 * \file            application.c
 * \brief           Read one EEPROM page without writing device storage
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "application.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/** \brief Use the same boot clock for component and bus deadlines. */
static nx_time_us_t read_clock(void* context) {
    (void)context;
    return nx_time_now_us();
}

int read_eeprom(const nx_i2c_endpoint_t* endpoint,
                uint8_t page[NX_AT24C02_PAGE_BYTES]) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS ||
        start.remaining_effects != 0U) {
        if (start.remaining_effects != 0U && nx_platform_stop() != NX_SUCCESS) {
            return 2;
        }
        return 1;
    }
    const nx_clock_t clock = {read_clock, NULL};
    nx_at24c02_t device = {0};
    const nx_i2c_port_t* bus = nx_factory_i2c_ref(NX_I2C_REF_BUS);
    nx_result_t result = nx_i2c_endpoint_on_port(endpoint, bus)
                             ? nx_at24c02_init(&device, endpoint, clock, 3U)
                             : NX_ERROR_STATE;
    if (result == NX_SUCCESS) {
        nx_time_us_t deadline;
        result = nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline);
        if (result == NX_SUCCESS) {
            result = nx_at24c02_read(&device, 0U, page, NX_AT24C02_PAGE_BYTES,
                                     deadline);
        }
        if (nx_at24c02_stop(&device) != NX_SUCCESS) {
            return 3;
        }
    }
    if (nx_platform_stop() != NX_SUCCESS) {
        return 4;
    }
    return result == NX_SUCCESS ? 0 : 5;
}
