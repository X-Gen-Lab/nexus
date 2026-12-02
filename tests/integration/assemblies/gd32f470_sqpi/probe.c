/**
 * \file probe.c
 * \brief Bounded scalar PSRAM access and restoration at page and chip edges
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "probe.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
static nx_result_t access_byte(const nx_external_bus_port_t* bus,
                               const nx_memory_window_lease_t* loan,
                               size_t offset, uint8_t* data, bool write) {
    if (offset >= loan->bytes || offset > UINTPTR_MAX - loan->address)
        return NX_ERROR_INVALID;
    nx_time_us_t begin = nx_time_now_us();
    for (unsigned i = 0; i < 65536U; i++) {
        nx_time_us_t now = nx_time_now_us();
        if (now < begin)
            return NX_ERROR_STATE;
        if (now - begin <= 1U)
            continue;
        if (nx_external_bus_port_state(bus) != NX_EXTERNAL_BUS_PREPARED)
            return NX_ERROR_STATE;
        volatile uint8_t* p = (volatile uint8_t*)(loan->address + offset);
        if (write)
            *p = *data;
        else
            *data = *p;
        nx_arch_dsb();
        return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t aps6404_probe(aps6404_probe_t* s, const nx_external_bus_port_t* bus,
                          const nx_memory_window_port_t* ram) {
    static const size_t offsets[] = {0, 1, 31, 32, 1022, 1023, 1024, 0x7fffff};
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->loan.owner) {
        nx_memory_window_geometry_t geometry;
        nx_result_t r = nx_memory_window_port_geometry(ram, &geometry);
        if (r != NX_SUCCESS)
            return r;
        if (geometry.address != 0x60000000U || geometry.bytes != 0x800000U ||
            geometry.startup_backing)
            return NX_ERROR_STATE;
        r = nx_memory_window_port_acquire(ram, &s->loan);
        if (r != NX_SUCCESS)
            return r;
        s->changed = 0;
        for (size_t i = 0; i < sizeof(s->saved) && r == NX_SUCCESS; ++i)
            r = access_byte(bus, &s->loan, offsets[i], &s->saved[i], false);
        while (s->changed < sizeof(s->saved) && r == NX_SUCCESS) {
            uint8_t pattern = (uint8_t)(0x31U + s->changed * 19U);
            r = access_byte(bus, &s->loan, offsets[s->changed], &pattern, true);
            if (r == NX_SUCCESS)
                ++s->changed;
        }
        for (size_t i = 0; i < s->changed && r == NX_SUCCESS; ++i) {
            uint8_t value;
            r = access_byte(bus, &s->loan, offsets[i], &value, false);
            if (r == NX_SUCCESS && value != (uint8_t)(0x31U + i * 19U))
                r = NX_ERROR_IO;
        }
        s->result = r;
    }
    while (s->changed) {
        size_t i = s->changed - 1U;
        nx_result_t restored =
            access_byte(bus, &s->loan, offsets[i], &s->saved[i], true);
        if (restored != NX_SUCCESS)
            return restored;
        --s->changed;
    }
    nx_result_t release =
        nx_memory_window_port_release(ram, &s->loan, s->loan.epoch);
    return release == NX_SUCCESS ? s->result : release;
}
