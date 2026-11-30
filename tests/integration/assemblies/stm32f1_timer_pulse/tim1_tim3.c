/**
 * \file            tim1_tim3.c
 * \brief           Exercise a finite TIM1 update and TIM3 ITR0 pulse pair.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/timer_pulse.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static const uint32_t width = 250U;
static nx_timer_pulse_request_t lead_request;
static nx_timer_pulse_request_t follow_request;

static nx_result_t prepare(nx_timer_pulse_request_t* request,
                           nx_time_us_t deadline) {
    nx_request_initialize(&request->base);
    request->width_ticks = &width;
    request->channel_count = 1U;
    return nx_request_prepare(&request->base, deadline);
}

static bool completed(const nx_timer_pulse_request_t* request) {
    nx_result_t result = NX_ERROR_STATE;
    size_t periods = 0U;
    return nx_request_result(&request->base, &result, &periods) == NX_SUCCESS &&
           result == NX_SUCCESS && periods == 1U;
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_timer_pulse_t* lead =
        nx_factory_timer_pulse_ref(NX_TIMER_PULSE_REF_LEAD);
    const nx_timer_pulse_t* follow =
        nx_factory_timer_pulse_ref(NX_TIMER_PULSE_REF_FOLLOW);
    nx_time_us_t deadline;
    nx_timer_pulse_state_t armed;
    if (lead == NULL || follow == NULL ||
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline) !=
            NX_SUCCESS ||
        prepare(&lead_request, deadline) != NX_SUCCESS ||
        prepare(&follow_request, deadline) != NX_SUCCESS ||
        nx_timer_pulse_port_submit(follow, &follow_request) != NX_SUCCESS ||
        nx_timer_pulse_port_state(follow, &armed) != NX_SUCCESS ||
        !armed.armed || armed.running ||
        nx_timer_pulse_port_submit(lead, &lead_request) != NX_SUCCESS) {
        (void)nx_platform_stop();
        return 2;
    }

    do {
        (void)nx_timer_pulse_port_service(lead);
        (void)nx_timer_pulse_port_service(follow);
        if (completed(&lead_request) && completed(&follow_request))
            return nx_platform_stop() == NX_SUCCESS ? 0 : 3;
    } while (!nx_deadline_expired(deadline, nx_time_now_us()));
    (void)nx_platform_stop();
    return 3;
}
