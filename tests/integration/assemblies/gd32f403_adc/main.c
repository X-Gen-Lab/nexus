/**
 * \file            main.c
 * \brief           One ADC0 sample on the GD32F403ZET6 PC0 package input
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_adc_port_t* port = nx_factory_adc_ref(NX_ADC_REF_SENSOR);
    size_t count = 0;
    uint16_t sample = 0;
    nx_result_t status = nx_adc_port_sample(
        port, &sample, 1, nx_deadline_after(nx_time_now_us(), 1000U), &count);
    nx_result_t stopped = nx_platform_stop();
    return status == NX_SUCCESS && stopped == NX_SUCCESS && count == 1U &&
                   sample <= 4095U
               ? 0
               : 2;
}
