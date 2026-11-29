/**
 * \file            main.c
 * \brief           Link exact fixed PWM providers through public interfaces.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#if defined(NX_PWM_GROUP_REF_DRIVE)
/** \brief Arm a complete pair through the same public interface as F4. */
static bool exercise_group(const nx_pwm_group_t* group) {
    const uint32_t initial[] = {125U, 250U};
    const uint32_t next[] = {500U, 1000U};
    const nx_pwm_group_frame_t first = {initial, 2U, 0U};
    const nx_pwm_group_frame_t updated = {next, 2U, 0U};
    nx_pwm_group_state_t state;
    const bool started = nx_pwm_group_commit(group, &first) == NX_SUCCESS &&
                         nx_pwm_group_start(group) == NX_SUCCESS &&
                         nx_pwm_group_commit(group, &updated) == NX_SUCCESS &&
                         nx_pwm_group_state(group, &state) == NX_SUCCESS &&
                         state.tick_hz == 1000000U &&
                         state.period_ticks == 1000U &&
                         state.channel_count == 2U && state.running;
    return nx_pwm_group_stop(group) == NX_SUCCESS && started;
}
#else
/** \brief Verify one immutable timebase and its staged duty. */
static bool exercise(const nx_pwm_port_t* port, uint32_t period) {
    nx_pwm_state_t state;
    return nx_pwm_port_start(port) == NX_SUCCESS &&
           nx_pwm_port_set(port, period, period / 2U) == NX_SUCCESS &&
           nx_pwm_port_state(port, &state) == NX_SUCCESS &&
           state.tick_hz == 1000000U && state.period_ticks == period &&
           state.duty_ticks == period / 2U && state.running;
}
#endif

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }
#if defined(NX_PWM_GROUP_REF_DRIVE)
    const bool valid =
        exercise_group(nx_factory_pwm_group_ref(NX_PWM_GROUP_REF_DRIVE));
#else
    const nx_pwm_port_t* const primary =
        nx_factory_pwm_ref(NX_PWM_REF_WAVEFORM);
    bool valid = exercise(primary, 1000U);
#if defined(NX_PWM_REF_WAVEFORM16)
    const nx_pwm_port_t* const second =
        nx_factory_pwm_ref(NX_PWM_REF_WAVEFORM16);
    const nx_pwm_port_t* const third =
        nx_factory_pwm_ref(NX_PWM_REF_WAVEFORM17);
    valid = exercise(second, 800U) && valid;
    valid = exercise(third, 600U) && valid;
    valid = nx_pwm_port_stop(third) == NX_SUCCESS && valid;
    valid = nx_pwm_port_stop(second) == NX_SUCCESS && valid;
#endif
    valid = nx_pwm_port_stop(primary) == NX_SUCCESS && valid;
#endif
    const nx_result_t closed = nx_platform_stop();
    return valid && closed == NX_SUCCESS ? 0 : 2;
}
