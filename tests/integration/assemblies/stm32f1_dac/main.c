/**
 * \file            main.c
 * \brief           Consume the selected F1 DAC through the typed factory.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#if defined(NX_DAC_REF_TIMED)
/** \brief Observe one exact hardware latch before submitting the next code. */
static bool write_and_observe(const nx_dac_port_t* output, uint16_t code,
                              nx_time_us_t deadline) {
    while (!nx_deadline_expired(deadline, nx_time_now_us())) {
        const nx_result_t submitted =
            nx_dac_port_write(output, NX_DAC_CHANNEL_1, code);
        if (submitted == NX_ERROR_BUSY)
            continue;
        if (submitted != NX_SUCCESS)
            return false;
        while (!nx_deadline_expired(deadline, nx_time_now_us())) {
            nx_dac_state_t state;
            if (nx_dac_port_state(output, &state) != NX_SUCCESS ||
                state.faulted)
                return false;
            if (state.output_codes[0] == code)
                return true;
        }
        break;
    }
    return false;
}
#elif defined(NX_DAC_REF_DMA)
/** \brief Keep both static borrows alive through the finite join. */
static bool play(const nx_dac_tx_port_t* tx, nx_time_us_t deadline) {
    static uint16_t frames[] = {512U, 1024U};
    static nx_dac_tx_request_t request;
    nx_request_initialize(&request.base);
    if (nx_dac_tx_prepare(&request, frames, sizeof(frames), 1000U, deadline) !=
            NX_SUCCESS ||
        nx_dac_tx_port_submit(tx, &request) != NX_SUCCESS)
        return false;

    const nx_time_us_t drain = nx_deadline_after(deadline, 1000U);
    while (nx_request_state(&request.base) != NX_REQUEST_SETTLED &&
           !nx_deadline_expired(drain, nx_time_now_us()))
        nx_dac_tx_port_service(tx);
    nx_result_t result;
    size_t transferred;
    return nx_request_result(&request.base, &result, &transferred) ==
               NX_SUCCESS &&
           result == NX_SUCCESS && transferred == sizeof(frames);
}
#endif

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
#if defined(NX_DAC_REF_TIMED)
    const nx_dac_port_t* output = nx_factory_dac_ref(NX_DAC_REF_TIMED);
    nx_dac_info_t info;
    const nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 20000U);
    const bool operation =
        nx_dac_port_info(output, &info) == NX_SUCCESS && info.timer_trigger &&
        info.code_bits == 12U &&
        nx_dac_port_start(output, 1000U, deadline) == NX_SUCCESS &&
        write_and_observe(output, 512U, deadline) &&
        write_and_observe(output, 1024U, deadline);
#elif defined(NX_DAC_REF_DMA)
    const nx_dac_port_t* output = nx_factory_dac_ref(NX_DAC_REF_DMA);
    const nx_dac_tx_port_t* tx = nx_factory_dac_tx_ref(NX_DAC_REF_DMA);
    const nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 20000U);
    nx_dac_state_t state;
    const bool operation = play(tx, deadline) &&
                           nx_dac_port_state(output, &state) == NX_SUCCESS &&
                           state.output_codes[0] == 1024U;
#else
    const nx_dac_port_t* output = nx_factory_dac_ref(NX_DAC_REF_OUTPUT);
    nx_dac_info_t info;
    nx_dac_state_t state;
    const nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 1000U);
    const bool operation =
        nx_dac_port_info(output, &info) == NX_SUCCESS &&
        info.code_bits == 12U && info.maximum_code == 4095U &&
        nx_dac_port_start(output, 0U, deadline) == NX_SUCCESS &&
        nx_dac_port_write(output, FIXTURE_DAC_CHANNEL, 512U) == NX_SUCCESS &&
        nx_dac_port_state(output, &state) == NX_SUCCESS &&
        state.output_codes[FIXTURE_DAC_CHANNEL - 1] == 512U;
#endif
    const nx_result_t parked = nx_dac_port_stop(output, deadline);
    const nx_result_t stopped = nx_platform_stop();
    return operation && parked == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 2;
}
