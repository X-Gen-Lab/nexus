/**
 * \file main.c
 * \brief Public modulo position and finite captured edge observations.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static nx_timer_capture_event_t events[4];
int main(void) {
    nx_platform_start_result_t ready = nx_platform_start();
    if (ready.primary != NX_SUCCESS || ready.cleanup != NX_SUCCESS)
        return 1;
    const nx_timer_capture_t* capture =
        nx_factory_timer_capture_ref(NX_TIMER_CAPTURE_REF_INPUT);
    const nx_encoder_t* encoder =
        nx_factory_encoder_ref(NX_ENCODER_REF_POSITION);
    nx_timer_capture_event_t event;
    nx_encoder_sample_t position;
    nx_encoder_state_t encoder_state;
    nx_timer_capture_state_t capture_state;
    if (nx_encoder_start(encoder) != NX_SUCCESS ||
        nx_timer_capture_start(capture, events, 4) != NX_SUCCESS ||
        nx_encoder_read(encoder, &position) != NX_SUCCESS ||
        nx_encoder_state(encoder, &encoder_state) != NX_SUCCESS ||
        nx_timer_capture_state(capture, &capture_state) != NX_SUCCESS)
        return 2;
    nx_result_t detached = nx_timer_capture_stop(capture);
    if (detached == NX_ERROR_BUSY) {
        while (nx_timer_capture_read(capture, &event) == NX_SUCCESS) {
        }
        detached = nx_timer_capture_stop(capture);
    }
    const nx_result_t stopped = nx_encoder_stop(encoder);
    return detached == NX_SUCCESS && stopped == NX_SUCCESS &&
                   encoder_state.counter_bits == 32U &&
                   capture_state.counter_bits == 16U &&
                   nx_platform_stop() == NX_SUCCESS
               ? 0
               : 3;
}
