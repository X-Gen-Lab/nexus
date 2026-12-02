/**
 * \file            main.c
 * \brief           Off-board PWM consumer for the reviewed PA6 output route
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus/io/timer.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
int main(void) {
    nx_platform_start_result_t boot = nx_platform_start();
    if (boot.primary != NX_SUCCESS || boot.cleanup != NX_SUCCESS)
        return 1;
    nx_time_us_t first = nx_time_now_us();
    const nx_pwm_port_t* pwm = nx_factory_pwm_ref(NX_PWM_REF_PULSE);
    nx_pwm_state_t state;
    nx_result_t status = nx_pwm_port_start(pwm);
    if (status == NX_SUCCESS)
        status = nx_pwm_port_set(pwm, 1000U, 750U);
    if (status == NX_SUCCESS)
        status = nx_pwm_port_state(pwm, &state);
    int result = (status == NX_SUCCESS && state.running &&
                  state.duty_ticks == 750U && state.tick_hz == 1000000U)
                     ? 0
                     : 2;
    nx_time_us_t second = nx_time_now_us();
    if (first == UINT64_MAX || second == UINT64_MAX || second < first)
        result = 5;
    if (nx_pwm_port_stop(pwm) != NX_SUCCESS)
        result = 3;
    if (nx_platform_stop() != NX_SUCCESS)
        result = 4;
    return result;
}
