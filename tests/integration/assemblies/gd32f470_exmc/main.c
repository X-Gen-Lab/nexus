/**
 * \file            main.c
 * \brief           Read both ends of the explicitly wired, leased SRAM
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static volatile uint16_t observed_endpoints;

int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_memory_window_port_t* ram =
        nx_factory_memory_window_ref(NX_MEMORY_WINDOW_REF_WORK_SRAM);
    nx_memory_window_lease_t loan = {0};
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_BANKED);
    nx_result_t status = NX_ERROR_STATE;
    if (nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED)
        status = nx_memory_window_port_acquire(ram, &loan);
    if (status == NX_SUCCESS) {
        const volatile uint16_t* words = (const volatile uint16_t*)loan.address;
        observed_endpoints = words[0] ^ words[loan.bytes / sizeof(*words) - 1U];
        status = nx_memory_window_port_release(ram, &loan, loan.epoch);
    }
    nx_result_t stopped = nx_platform_stop();
    return status == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 2;
}
