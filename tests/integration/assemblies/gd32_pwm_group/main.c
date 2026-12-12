/**
 * \file main.c
 * \brief Stage a complete edge-aligned three-shunt modulation plan on TIMER0.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/current.h"
#include "nexus/control/modulation.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
static volatile bool allow_logic_probe;
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_pwm_group_t* phases =
        nx_factory_pwm_group_ref(NX_PWM_GROUP_REF_PHASES);
    nx_pwm_group_state_t state;
    if (nx_pwm_group_state(phases, &state) != NX_SUCCESS || state.running ||
        state.quarantined || state.channel_count != 3U ||
        state.period_ticks != 1000U || state.tick_hz != 1000000U ||
        state.deadtime_hz != 16000000U || state.deadtime_ticks != 16U)
        return 2;
    const nx_modulation_config_t carrier = {
        .topology = NX_MODULATION_THREE_SHUNT,
        .alignment = NX_MODULATION_EDGE_ALIGNED,
        .period_ticks = 1000U,
        .minimum_duty_ticks = 50U,
        .maximum_duty_ticks = 700U,
        .deadtime_ticks = 1U,
        .settling_ticks = 20U,
        .aperture_ticks = 4U,
        .conversion_ticks = 10U,
        .irq_ticks = 5U,
        .compute_ticks = 20U,
        .commit_before_ticks = 990U,
        .sensor_mask = NX_CURRENT_ALL_PHASES,
        .samples_per_trigger = 3U};
    nx_modulation_output_t plan;
    if (nx_modulation_phase_plan(&carrier,
                                 (nx_motor_ab_t){.alpha = 1.0F, .beta = 2.0F},
                                 24.0F, &plan) != NX_SUCCESS ||
        plan.phase_shifted || plan.sample_count != 1U ||
        plan.samples[0].phase_mask != NX_CURRENT_ALL_PHASES ||
        plan.start_ticks[0] || plan.start_ticks[1] || plan.start_ticks[2])
        return 3;
    const nx_pwm_group_frame_t frame = {plan.duty_ticks, 3U,
                                        plan.samples[0].tick};
    if (!state.fault) {
        if (nx_pwm_group_commit(phases, &frame) != NX_SUCCESS)
            return 4;
        if (allow_logic_probe && nx_pwm_group_start(phases) != NX_SUCCESS)
            return 5;
    }
    return nx_pwm_group_stop(phases) == NX_SUCCESS &&
                   nx_platform_stop() == NX_SUCCESS
               ? 0
               : 5;
}
