/**
 * \file            sleep.c
 * \brief           Guarded closed-domain sleep without clock reconfiguration
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/platform/clock_domain_sleep.h"
#include "system/stm32f407_clock.h"
#include "system/stm32f407_sleep.h"

/** \brief Actual source, PLL, bus mux/divisors and established Flash latency.
 */
static bool fixed_run(void) {
    return nx_stm32_clock_profile_matches(RCC, FLASH) &&
           (RCC->APB1LPENR & RCC_APB1LPENR_TIM2LPEN) != 0U;
}

nx_result_t nx_stm32f407_sleep(nx_clock_barrier_t barrier,
                               nx_clock_power_mode_t mode,
                               const uint32_t* wake_sequence, uint32_t expected,
                               bool* slept) {
    return nx_clock_domain_sleep_once(barrier, mode, wake_sequence, expected,
                                      slept, fixed_run);
}
