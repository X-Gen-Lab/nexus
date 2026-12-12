/**
 * \file            main.c
 * \brief           Stage one raw code and observe the digital timer latch
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/dac.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_dac_port_t* port = nx_factory_dac_ref(NX_DAC_REF_OUTPUT);
    nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 10000U);
    nx_result_t result = nx_dac_port_write(port, NX_DAC_CHANNEL_1, 2049U);
    if (result == NX_SUCCESS) {
        result = nx_dac_port_start(port, 1000U, deadline);
    }
    bool latched = false;
    for (unsigned attempts = 0U; attempts < 200000U && result == NX_SUCCESS;
         ++attempts) {
        nx_dac_state_t state;
        result = nx_dac_port_state(port, &state);
        if (result == NX_SUCCESS && state.output_codes[0] == 2049U) {
            latched = true;
            break;
        }
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            break;
        }
    }
    deadline = nx_deadline_after(nx_time_now_us(), 10000U);
    const nx_result_t stopped = nx_dac_port_stop(port, deadline);
    const nx_result_t closed = nx_platform_stop();
    return latched && stopped == NX_SUCCESS && closed == NX_SUCCESS ? 0 : 2;
}
