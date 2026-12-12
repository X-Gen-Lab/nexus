/**
 * \file            main.c
 * \brief           Exercise distinct addresses in the caller-owned SDRAM window
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/* Exercise the 24 halfword address bits plus the final halfword. Save and
 * restore each touched halfword while this task owns the whole U2 window. */
static bool address_check(const nx_memory_window_lease_t* loan) {
    if (loan->bytes != (32U << 20))
        return false;
    volatile uint16_t* words = (volatile uint16_t*)loan->address;
    size_t offsets[26] = {0};
    uint16_t saved[26];
    for (unsigned bit = 0; bit < 24U; ++bit)
        offsets[bit + 1U] = (size_t)1U << bit;
    offsets[25] = loan->bytes / sizeof(*words) - 1U;
    for (unsigned i = 0; i < 26U; ++i)
        saved[i] = words[offsets[i]];
    for (unsigned i = 0; i < 26U; ++i)
        words[offsets[i]] = (uint16_t)(0xa55aU ^ i);
    bool ok = true;
    for (unsigned i = 0; i < 26U; ++i)
        if (words[offsets[i]] != (uint16_t)(0xa55aU ^ i))
            ok = false;
    for (unsigned i = 0; i < 26U; ++i)
        words[offsets[i]] = saved[i];
    return ok;
}
int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_external_bus_port_t* bus =
        nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_MEMORY);
    const nx_memory_window_port_t* ram =
        nx_factory_memory_window_ref(NX_MEMORY_WINDOW_REF_RAM);
    nx_memory_window_lease_t loan = {0};
    bool ok = false;
    if (nx_external_bus_port_state(bus) == NX_EXTERNAL_BUS_PREPARED &&
        nx_memory_window_port_acquire(ram, &loan) == NX_SUCCESS) {
        ok = address_check(&loan);
        if (nx_memory_window_port_release(ram, &loan, loan.epoch) != NX_SUCCESS)
            ok = false;
    }
    return nx_platform_stop() == NX_SUCCESS && ok ? 0 : 2;
}
