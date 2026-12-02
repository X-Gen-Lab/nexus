/**
 * \file            trim.c
 * \brief           Read back a caller-supplied trim with PB0 de-energized
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#include "nexus/soc/gd32_iref_trim.h"

_Static_assert(NX_EXAMPLE_IREF_TRIM_CODE >= 0 &&
                   NX_EXAMPLE_IREF_TRIM_CODE <= 31,
               "The GD32 raw IREF trim code must fit five bits");

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_current_ref_port_t* port =
        nx_factory_current_ref_ref(NX_CURRENT_REF_REF_BIAS);
    uint32_t code = UINT32_MAX;
    nx_result_t result =
        nx_gd32_iref_trim_write(port, NX_EXAMPLE_IREF_TRIM_CODE);
    if (result == NX_SUCCESS)
        result = nx_gd32_iref_trim_read(port, &code);
    const nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS &&
                   code == NX_EXAMPLE_IREF_TRIM_CODE
               ? 0
               : 2;
}
