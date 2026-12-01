/**
 * \file            main.c
 * \brief           Consume the selected FSMC SRAM, CN16 or NAND endpoint.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#if defined(NX_NAND_REF_MEDIA)
static nx_nand_request_t request;
static uint8_t page[512];
static uint8_t spare[16];

/** \brief Observe geometry, identity and one raw page without writing media. */
static bool read_nand(const nx_nand_port_t* nand) {
    const nx_nand_geometry_t* geometry = nx_nand_geometry(nand);
    uint8_t identity[2];
    if (geometry == NULL || geometry->page_bytes != sizeof(page) ||
        geometry->oob_bytes != sizeof(spare) ||
        nx_nand_id(nand, identity, sizeof(identity)) != NX_SUCCESS ||
        identity[0] != 0x20U || identity[1] != 0x76U) {
        return false;
    }
    nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 100000U);
    nx_request_initialize(&request.base);
    if (nx_nand_prepare(&request, deadline) != NX_SUCCESS) {
        return false;
    }
    request.operation = NX_NAND_READ_PAGE;
    request.data = page;
    request.bytes = sizeof(page);
    request.oob = spare;
    request.oob_bytes = sizeof(spare);
    if (nx_nand_submit(nand, &request) != NX_SUCCESS) {
        return false;
    }
    for (unsigned poll = 0U; poll < 4096U; ++poll) {
        nx_result_t result;
        size_t bytes;
        (void)nx_nand_service(nand);
        if (nx_request_result(&request.base, &result, &bytes) == NX_SUCCESS) {
            return result == NX_SUCCESS &&
                   bytes == sizeof(page) + sizeof(spare);
        }
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            break;
        }
    }
    (void)nx_nand_cancel(nand, &request);
    return false;
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_BANKED);
    const nx_nand_port_t* nand = nx_factory_nand_ref(NX_NAND_REF_MEDIA);
    bool valid = nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED &&
                 read_nand(nand);
    return nx_platform_stop() == NX_SUCCESS && valid ? 0 : 2;
}
#elif defined(NX_PARALLEL16_REF_PANEL)
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_BANKED);
    const nx_parallel16_endpoint_t* panel =
        nx_factory_parallel16_ref(NX_PARALLEL16_REF_PANEL);
    /* Exercise the selected face without issuing a panel command. */
    const bool valid =
        nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED &&
        nx_parallel16_endpoint_command(panel, 0U, nx_time_now_us()) ==
            NX_ERROR_TIMEOUT;
    return nx_platform_stop() == NX_SUCCESS && valid ? 0 : 2;
}
#else
static volatile bool exercise_memory;

int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_BANKED);
    const nx_memory_window_port_t* window =
        nx_factory_memory_window_ref(NX_MEMORY_WINDOW_REF_WORK_SRAM);
    nx_memory_window_lease_t lease = {0};
    nx_memory_window_geometry_t layout = {0};
    bool valid =
        nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED &&
        nx_memory_window_port_geometry(window, &layout) == NX_SUCCESS &&
        nx_memory_window_port_acquire(window, &lease) == NX_SUCCESS;
    if (valid) {
        valid = lease.address == UINT32_C(0x68000000) &&
                lease.bytes == 1048576U && layout.address == lease.address &&
                layout.bytes == lease.bytes && !layout.startup_backing;
        if (valid && exercise_memory) {
            volatile uint8_t* bytes = (volatile uint8_t*)lease.address;
            volatile uint16_t* words = (volatile uint16_t*)lease.address;
            bytes[lease.bytes - 1U] = 0x5AU;
            words[0] = 0xA55AU;
            valid = bytes[lease.bytes - 1U] == 0x5AU && words[0] == 0xA55AU;
        }
        valid = nx_memory_window_port_release(window, &lease, lease.epoch) ==
                    NX_SUCCESS &&
                valid;
    }
    return nx_platform_stop() == NX_SUCCESS && valid ? 0 : 2;
}
#endif
