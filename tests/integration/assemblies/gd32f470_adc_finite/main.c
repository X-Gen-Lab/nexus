/**
 * \file main.c
 * \brief Sample sixteen PC0 conversions at 1 kHz using a finite DMA block
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-02
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static uint16_t samples[16];
int main(void) {
    nx_platform_start_result_t platform = nx_platform_start();
    if (platform.primary != NX_SUCCESS || platform.cleanup != NX_SUCCESS)
        return 1;
    const nx_adc_port_t* adc = nx_factory_adc_ref(NX_ADC_REF_SENSOR);
    nx_stream_t stream = {0};
    nx_stream_slot_t slot = {.data = (uint8_t*)samples,
                             .capacity = sizeof(samples)};
    nx_stream_block_t value = {0};
    nx_result_t r = nx_stream_initialize(&stream, &slot, 1);
    if (r == NX_SUCCESS)
        r = nx_adc_port_stream_start(adc, &stream, 1000);
    nx_time_us_t end = nx_deadline_after(nx_time_now_us(), 50000);
    bool received = false;
    while (r == NX_SUCCESS && nx_time_now_us() < end) {
        nx_result_t step = nx_adc_port_stream_service(adc);
        if (step != NX_SUCCESS && step != NX_ERROR_BUSY) {
            r = step;
            break;
        }
        if (nx_stream_acquire(&stream, &value) == NX_SUCCESS) {
            received = value.length == sizeof(samples);
            for (size_t i = 0; i < 16; i++)
                if (samples[i] > 4095)
                    received = false;
            if (nx_stream_release(&stream, &value) != NX_SUCCESS)
                received = false;
            break;
        }
    }
    while (nx_adc_port_stream_stop(adc) == NX_ERROR_BUSY) {
    }
    return nx_platform_stop() == NX_SUCCESS && r == NX_SUCCESS && received ? 0
                                                                           : 2;
}
