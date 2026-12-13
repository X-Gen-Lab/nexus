/**
 * \file            sleep.c
 * \brief           F470 shallow Sleep-now preserving the current timer epoch
 * \author          Nexus Team

 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_provider.h"
#include "nexus/platform/clock_domain_sleep.h"
#include "nexus/soc/gd32f470_sleep.h"

static bool timer_runs_in_sleep(void) {
    return nx_gd32_system_ready() &&
           (RCU_APB1SPEN & RCU_APB1SPEN_TIMER1SPEN) != 0U;
}

nx_result_t nx_gd32f470_sleep(nx_clock_barrier_t barrier,
                              const uint32_t* wake_sequence, uint32_t expected,
                              bool* slept) {
    return nx_clock_domain_sleep_once(barrier, NX_CLOCK_SHALLOW_SLEEP,
                                      wake_sequence, expected, slept,
                                      timer_runs_in_sleep);
}
