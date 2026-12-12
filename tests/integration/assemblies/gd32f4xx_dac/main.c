/**
 * \file            main.c
 * \brief           Public direct DAC consumer; analog hardware is not qualified
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_dac_port_t* port = nx_factory_dac_ref(NX_DAC_REF_ANALOG);
    nx_dac_info_t info;
    nx_result_t result = nx_dac_port_info(port, &info);
    if (result == NX_SUCCESS)
        result = nx_dac_port_start(port, 0U,
                                   nx_deadline_after(nx_time_now_us(), 1000U));
    if (result == NX_SUCCESS) {
        if (info.channel_mask == 3U)
            result = nx_dac_port_write_pair(port, 123U, 234U);
        else
            result = nx_dac_port_write(port, info.channel_mask == 1U ? 1U : 2U,
                                       123U);
    }
    if (result == NX_SUCCESS)
        result =
            nx_dac_port_stop(port, nx_deadline_after(nx_time_now_us(), 1000U));
    nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 2;
}
