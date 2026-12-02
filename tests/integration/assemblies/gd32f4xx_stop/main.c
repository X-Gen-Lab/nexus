/**
 * \file            main.c
 * \brief           Wake from KEY_UP then use a freshly started TIMER1 epoch
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/clock_domain_owner.h"
#include "nexus/soc/gd32f470_stop.h"
#include "nexus_bindings.h"

static nx_clock_domain_t s_domain;

int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    nx_clock_barrier_t barrier;
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS ||
        nx_clock_domain_construct(&s_domain, 1U) != NX_SUCCESS ||
        nx_clock_domain_close(&s_domain, &barrier) != NX_SUCCESS)
        return 1;
    nx_gd32f470_stop_result_t event = nx_gd32f470_stop_enter(barrier);
    if (event.recovery_required)
        event = nx_gd32f470_stop_recover(barrier);
    if (!event.run_restored || nx_clock_domain_reopen(barrier) != NX_SUCCESS)
        return 2;
    nx_time_us_t fresh = nx_time_now_us();
    return event.primary == NX_SUCCESS && event.time_retired &&
                   fresh >= event.after_us && fresh != UINT64_MAX &&
                   nx_platform_stop() == NX_SUCCESS
               ? 0
               : 3;
}
