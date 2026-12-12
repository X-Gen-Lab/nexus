/**
 * \file            main.c
 * \brief           Platform time and application-owned guarded Sleep-now
 * \author          Nexus Team

 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/clock_domain_owner.h"
#include "nexus/core/time.h"
#include "nexus/soc/gd32f470_sleep.h"
#include "nexus_bindings.h"

static nx_clock_domain_t s_domain;
static uint32_t s_wake_sequence;

int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    nx_clock_barrier_t barrier;
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS ||
        nx_clock_domain_construct(&s_domain, 1U) != NX_SUCCESS ||
        nx_clock_domain_close(&s_domain, &barrier) != NX_SUCCESS)
        return 1;
    nx_time_us_t before = nx_time_now_us();
    bool slept = false;
    nx_result_t idle = nx_gd32f470_sleep(barrier, &s_wake_sequence, 0U, &slept);
    nx_time_us_t after = nx_time_now_us();
    nx_result_t open = nx_clock_domain_reopen(barrier);
    nx_result_t stopped = nx_platform_stop();
    return idle == NX_SUCCESS && slept && after >= before &&
                   after != UINT64_MAX && open == NX_SUCCESS &&
                   stopped == NX_SUCCESS
               ? 0
               : 2;
}
