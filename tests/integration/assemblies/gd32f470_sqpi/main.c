/**
 * \file main.c
 * \brief Access the explicitly selected external AP Memory device
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
#include "probe.h"
static aps6404_probe_t probe;
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    nx_result_t r = aps6404_probe(
        &probe, nx_factory_external_bus_ref(NX_EXTERNAL_BUS_REF_BANKED),
        nx_factory_memory_window_ref(NX_MEMORY_WINDOW_REF_PSRAM));
    nx_result_t stop = nx_platform_stop();
    return r == NX_SUCCESS && stop == NX_SUCCESS ? 0 : 2;
}
