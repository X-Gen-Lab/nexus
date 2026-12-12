/**
 * \file probe.h
 * \brief Access the external fixture through its public memory window
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_APS6404_PROBE_H
#define NX_APS6404_PROBE_H
#include "nexus/io/external_bus.h"
#include "nexus/io/memory_window.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_memory_window_lease_t loan;
    uint8_t saved[8];
    size_t changed;
    nx_result_t result;
} aps6404_probe_t;
nx_result_t aps6404_probe(aps6404_probe_t*, const nx_external_bus_port_t*,
                          const nx_memory_window_port_t*);
#ifdef __cplusplus
}
#endif
#endif
