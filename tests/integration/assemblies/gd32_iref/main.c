/**
 * \file            main.c
 * \brief           Observe the assembled GD32 current reference
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/* Default zero keeps the pin de-energized. Set only with a suitable load. */
static volatile int32_t requested_ua;
int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_current_ref_port_t* port =
        nx_factory_current_ref_ref(NX_CURRENT_REF_REF_BIAS);
    int32_t nominal = requested_ua;
    nx_current_ref_setting_t observed;
    nx_result_t result = nx_current_ref_port_set(port, nominal);
    if (result == NX_SUCCESS)
        result = nx_current_ref_port_setting(port, &observed);
    nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS &&
                   observed.setpoint_ua == nominal
               ? 0
               : 2;
}
