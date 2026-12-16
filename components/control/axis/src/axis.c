/**
 * \file            axis.c
 * \brief           Single-owner rotary control with finite command authority
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-24
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/axis.h"
#include "../../storage_private.h"
#include <float.h>
#include <math.h>

static float bounded(float value, float minimum, float maximum) {
    return fminf(maximum, fmaxf(minimum, value));
}

static bool valid_parameters(const nx_axis_parameters_t* p) {
    return p != NULL && p->revision != 0 && isfinite(p->velocity_kp) &&
           p->velocity_kp >= 0 && isfinite(p->velocity_ki) &&
           p->velocity_ki >= 0 && isfinite(p->tracking_rate_per_s) &&
           p->tracking_rate_per_s >= 0 && isfinite(p->integral_limit_a) &&
           p->integral_limit_a >= 0 && isfinite(p->position_kp) &&
           p->position_kp >= 0 && isfinite(p->current_limit_a) &&
           p->current_limit_a > 0 && isfinite(p->stop_feedforward_a) &&
           fabsf(p->stop_feedforward_a) <= p->current_limit_a &&
           isfinite(p->velocity_limit_rad_s) && p->velocity_limit_rad_s > 0 &&
           isfinite(p->acceleration_rad_s2) && p->acceleration_rad_s2 > 0 &&
           isfinite(p->minimum_position_rad) &&
           isfinite(p->maximum_position_rad) &&
           p->minimum_position_rad < p->maximum_position_rad &&
           isfinite(p->position_tolerance_rad) &&
           p->position_tolerance_rad >= 0 &&
           isfinite(p->velocity_tolerance_rad_s) &&
           p->velocity_tolerance_rad_s >= 0;
}

static bool valid_feedback(const nx_axis_t* axis,
                           const nx_axis_feedback_t* feedback,
                           nx_time_us_t now) {
    return feedback != NULL && feedback->valid && feedback->sequence != 0 &&
           feedback->clock_domain == axis->config.clock_domain &&
           feedback->epoch == axis->config.epoch &&
           feedback->interval_start <= feedback->sampled_at &&
           feedback->sampled_at <= now &&
           now - feedback->sampled_at <= axis->config.maximum_feedback_age_us &&
           isfinite(feedback->position_rad) &&
           isfinite(feedback->velocity_rad_s);
}

static nx_result_t fail_axis(nx_axis_t* axis, nx_result_t result) {
    if (axis->fault == NX_SUCCESS) {
        axis->fault = result;
    }
    axis->state = NX_AXIS_FAULT;
    axis->command_live = false;
    axis->command_pending = false;
    axis->settling = false;
    return result;
}

static void apply_parameters(nx_axis_t* axis) {
    if (axis->parameters_pending) {
        axis->parameters = axis->pending_parameters;
        axis->parameters_pending = false;
        axis->settling = false;
    }
}

nx_result_t nx_axis_initialize(nx_axis_t* axis, const nx_axis_config_t* config,
                               const nx_axis_parameters_t* parameters) {
    if (!nx_control_disjoint(axis, sizeof(*axis), config, sizeof(*config)) ||
        !nx_control_disjoint(axis, sizeof(*axis), parameters,
                             sizeof(*parameters)) ||
        config->clock_domain == 0 || config->epoch == 0 ||
        config->maximum_step_us == 0 || config->maximum_feedback_age_us == 0 ||
        (config->stop_policy != NX_AXIS_INHIBIT_AFTER_DWELL &&
         config->stop_policy != NX_AXIS_HOLD_ZERO_VELOCITY) ||
        !valid_parameters(parameters)) {
        return NX_ERROR_INVALID;
    }
    *axis = (nx_axis_t){0};
    axis->config = *config;
    axis->parameters = *parameters;
    axis->initialized = true;
    axis->state = NX_AXIS_DISABLED;
    return NX_SUCCESS;
}

nx_result_t nx_axis_enable(nx_axis_t* axis, const nx_axis_feedback_t* feedback,
                           nx_time_us_t now) {
    if (now == NX_DEADLINE_NEVER ||
        !nx_control_disjoint(axis, sizeof(*axis), feedback,
                             sizeof(*feedback))) {
        return NX_ERROR_INVALID;
    }
    if (!axis->initialized || axis->state != NX_AXIS_DISABLED ||
        axis->fault != NX_SUCCESS || now < axis->last_step ||
        now < axis->accepted_at || !valid_feedback(axis, feedback, now)) {
        return NX_ERROR_STATE;
    }
    apply_parameters(axis);
    axis->feedback = *feedback;
    axis->last_step = now;
    axis->velocity_reference_rad_s = feedback->velocity_rad_s;
    axis->integral_a = 0;
    axis->last_error_rad_s = 0;
    axis->last_feedforward_a = 0;
    axis->last_unsaturated_a = 0;
    axis->last_dt_s = 0;
    axis->tracked_sample_sequence = 0;
    /* Keep the last accepted sequence, receipt and time across a restart. */
    axis->command = (nx_axis_command_t){0};
    axis->command_live = false;
    axis->command_pending = false;
    axis->command_expired = false;
    axis->settling = false;
    axis->state = NX_AXIS_READY;
    axis->output =
        (nx_axis_output_t){.state = NX_AXIS_READY,
                           .parameters_revision = axis->parameters.revision};
    return NX_SUCCESS;
}

nx_result_t nx_axis_accept(nx_axis_t* axis, const nx_axis_command_t* command,
                           nx_time_us_t now) {
    if (now == NX_DEADLINE_NEVER ||
        !nx_control_disjoint(axis, sizeof(*axis), command, sizeof(*command)) ||
        (command->mode != NX_AXIS_CURRENT &&
         command->mode != NX_AXIS_VELOCITY &&
         command->mode != NX_AXIS_POSITION) ||
        command->sequence == 0 || command->received_at > now ||
        command->valid_until == NX_DEADLINE_NEVER ||
        !isfinite(command->position_rad) ||
        !isfinite(command->velocity_rad_s) || !isfinite(command->current_a)) {
        return NX_ERROR_INVALID;
    }
    if (now >= command->valid_until) {
        return NX_ERROR_TIMEOUT;
    }
    if (!axis->initialized ||
        (axis->state != NX_AXIS_READY && axis->state != NX_AXIS_RUNNING) ||
        axis->fault != NX_SUCCESS || now < axis->last_step ||
        now < axis->accepted_at ||
        command->clock_domain != axis->config.clock_domain ||
        command->epoch != axis->config.epoch ||
        command->sequence <= axis->accepted_sequence ||
        (axis->accepted_sequence != 0 &&
         command->received_at < axis->pending_command.received_at)) {
        return NX_ERROR_STATE;
    }
    if (axis->parameters_pending) {
        return NX_ERROR_BUSY;
    }
    if (axis->command_live && command->mode != axis->command.mode) {
        return NX_ERROR_STATE;
    }
    nx_trajectory_plan_t plan = {0};
    if (command->mode == NX_AXIS_POSITION) {
        if (command->velocity_rad_s != 0 ||
            command->position_rad < axis->parameters.minimum_position_rad ||
            command->position_rad > axis->parameters.maximum_position_rad) {
            return NX_ERROR_INVALID;
        }
        if ((axis->command_live && !axis->output.trajectory_complete) ||
            fabsf(axis->feedback.velocity_rad_s) >
                axis->parameters.velocity_tolerance_rad_s) {
            return NX_ERROR_BUSY;
        }
        const nx_result_t result = nx_trajectory_plan(
            &plan, axis->feedback.position_rad, command->position_rad,
            axis->parameters.velocity_limit_rad_s,
            axis->parameters.acceleration_rad_s2);
        if (result != NX_SUCCESS) {
            return result;
        }
    }
    axis->pending_command = *command;
    axis->pending_trajectory = plan;
    axis->command_pending = true;
    axis->accepted_sequence = command->sequence;
    axis->accepted_at = now;
    return NX_SUCCESS;
}

static nx_result_t velocity_reference(const nx_axis_t* axis,
                                      const nx_axis_parameters_t* p,
                                      const nx_axis_command_t* command,
                                      const nx_axis_feedback_t* feedback,
                                      nx_time_us_t now, float dt_s,
                                      nx_axis_output_t* out) {
    float requested = 0;
    if (out->state == NX_AXIS_RUNNING) {
        if (command->mode == NX_AXIS_POSITION) {
            nx_trajectory_sample_t sample;
            const nx_trajectory_plan_t* plan = axis->command_pending
                                                   ? &axis->pending_trajectory
                                                   : &axis->trajectory;
            const float elapsed = (float)(now - out->adopted_at) * 1e-6F;
            const nx_result_t result =
                nx_trajectory_evaluate(plan, elapsed, &sample);
            if (result != NX_SUCCESS) {
                return result;
            }
            out->reference_position_rad = sample.position;
            out->trajectory_complete = sample.complete;
            requested =
                sample.velocity +
                p->position_kp * (sample.position - feedback->position_rad);
        } else {
            requested = command->velocity_rad_s;
        }
    }
    const float maximum_change = p->acceleration_rad_s2 * dt_s;
    const float limited =
        bounded(requested, -p->velocity_limit_rad_s, p->velocity_limit_rad_s);
    /* Following READY or CURRENT the seed is a measurement, which can
     * exceed the active reference limit. Preserve the actual observation. */
    const float start =
        bounded(axis->velocity_reference_rad_s, -p->velocity_limit_rad_s,
                p->velocity_limit_rad_s);
    const float change = limited - start;
    if (!isfinite(requested) || !isfinite(maximum_change) ||
        !isfinite(change)) {
        return NX_ERROR_EXHAUSTED;
    }
    out->requested_velocity_rad_s = requested;
    if (change > maximum_change) {
        out->reference_velocity_rad_s = start + maximum_change;
    } else if (change < -maximum_change) {
        out->reference_velocity_rad_s = start - maximum_change;
    } else {
        /* Adding the rounded difference can overshoot by one ulp. */
        out->reference_velocity_rad_s = limited;
    }
    /* A sub-resolution increment would otherwise retain the old reference
     * forever, including when the command has expired. */
    if (limited != start && out->reference_velocity_rad_s == start) {
        return NX_ERROR_EXHAUSTED;
    }
    return NX_SUCCESS;
}

static nx_result_t calculate_current(const nx_axis_parameters_t* p,
                                     const nx_axis_limits_t* limits,
                                     float error, float feedforward, float dt_s,
                                     float* integral_a, nx_axis_output_t* out) {
    const float proportional = p->velocity_kp * error;
    const float increment = p->velocity_ki * error * dt_s;
    const float candidate = *integral_a + increment;
    if (!isfinite(error) || !isfinite(proportional) || !isfinite(increment) ||
        !isfinite(candidate)) {
        return NX_ERROR_EXHAUSTED;
    }
    const float proposed =
        bounded(candidate, -p->integral_limit_a, p->integral_limit_a);
    const float trial = proportional + proposed + feedforward;
    if (!isfinite(trial)) {
        return NX_ERROR_EXHAUSTED;
    }
    /* The total actuator bound includes feed-forward and downstream derating.
     * Freeze only increments driving farther into the unavailable direction. */
    if (!((trial > limits->maximum_current_a && proposed > *integral_a) ||
          (trial < limits->minimum_current_a && proposed < *integral_a))) {
        *integral_a = proposed;
    }
    const float requested = proportional + *integral_a + feedforward;
    if (!isfinite(requested)) {
        return NX_ERROR_EXHAUSTED;
    }
    out->requested_current_a = requested;
    out->current_a = bounded(requested, limits->minimum_current_a,
                             limits->maximum_current_a);
    return NX_SUCCESS;
}

static bool dwell(nx_axis_t* axis, bool qualifies, nx_time_us_t now) {
    if (!qualifies) {
        axis->settling = false;
        return false;
    }
    if (!axis->settling) {
        axis->settling = true;
        axis->settling_since = now;
    }
    /* Eligibility begins at the control decision. Only actual observations
     * extend the dwell, even when a delayed sample predates that decision. */
    const nx_time_us_t observed = axis->feedback.sampled_at;
    return observed >= axis->settling_since &&
           observed - axis->settling_since >= axis->parameters.settling_us;
}

static void update_dwell(nx_axis_t* axis, nx_axis_output_t* result,
                         nx_time_us_t now) {
    const bool slow = fabsf(axis->feedback.velocity_rad_s) <=
                      axis->parameters.velocity_tolerance_rad_s;
    if (result->state == NX_AXIS_STOPPING) {
        if (!dwell(axis, slow && axis->velocity_reference_rad_s == 0, now)) {
            return;
        }
        if (axis->config.stop_policy == NX_AXIS_HOLD_ZERO_VELOCITY) {
            result->state = NX_AXIS_HOLDING;
        } else {
            result->state =
                result->fault == NX_SUCCESS ? NX_AXIS_READY : NX_AXIS_FAULT;
            axis->integral_a = 0;
            result->current_a = 0;
        }
    } else if (result->state == NX_AXIS_RUNNING &&
               axis->command.mode == NX_AXIS_POSITION) {
        result->target_reached =
            dwell(axis,
                  result->trajectory_complete && slow &&
                      fabsf(axis->command.position_rad -
                            axis->feedback.position_rad) <=
                          axis->parameters.position_tolerance_rad,
                  now);
    }
}

static bool valid_cycle(const nx_axis_t* axis,
                        const nx_axis_feedback_t* feedback,
                        const nx_axis_limits_t* limits, nx_time_us_t now,
                        float dt_s) {
    if (now == NX_DEADLINE_NEVER || now <= axis->last_step ||
        now < axis->accepted_at) {
        return false;
    }
    const nx_time_us_t elapsed = now - axis->last_step;
    const float expected_dt = (float)elapsed * 1e-6F;
    return elapsed <= axis->config.maximum_step_us && isfinite(dt_s) &&
           dt_s > 0 &&
           fabsf(dt_s - expected_dt) <= 1e-6F + 4 * FLT_EPSILON * expected_dt &&
           valid_feedback(axis, feedback, now) &&
           feedback->sampled_at > axis->feedback.sampled_at &&
           axis->feedback.sequence != UINT32_MAX &&
           feedback->sequence == axis->feedback.sequence + 1U &&
           isfinite(limits->minimum_current_a) &&
           isfinite(limits->maximum_current_a) &&
           limits->minimum_current_a <= 0 && limits->maximum_current_a >= 0;
}

nx_result_t nx_axis_step(nx_axis_t* axis, const nx_axis_feedback_t* feedback,
                         const nx_axis_limits_t* limits, nx_time_us_t now,
                         float dt_s, nx_axis_output_t* out) {
    if (!nx_control_span(axis, sizeof(*axis), _Alignof(nx_axis_t)) ||
        !nx_control_span(feedback, sizeof(*feedback),
                         _Alignof(nx_axis_feedback_t)) ||
        !nx_control_span(limits, sizeof(*limits), _Alignof(nx_axis_limits_t)) ||
        !nx_control_span(out, sizeof(*out), _Alignof(nx_axis_output_t)) ||
        nx_control_overlap(axis, sizeof(*axis), feedback, sizeof(*feedback)) ||
        nx_control_overlap(axis, sizeof(*axis), limits, sizeof(*limits)) ||
        nx_control_overlap(axis, sizeof(*axis), out, sizeof(*out)) ||
        nx_control_overlap(out, sizeof(*out), feedback, sizeof(*feedback)) ||
        nx_control_overlap(out, sizeof(*out), limits, sizeof(*limits))) {
        return NX_ERROR_INVALID;
    }
    if (!axis->initialized || axis->state == NX_AXIS_DISABLED ||
        axis->state == NX_AXIS_FAULT) {
        return NX_ERROR_STATE;
    }
    if (!valid_cycle(axis, feedback, limits, now, dt_s)) {
        return fail_axis(axis, NX_ERROR_STATE);
    }

    /* Read the selected snapshots in place. No adoption or history update
     * is visible if trajectory evaluation or the PI calculation fails. */
    const nx_axis_parameters_t* p = axis->parameters_pending
                                        ? &axis->pending_parameters
                                        : &axis->parameters;
    const nx_axis_command_t* command =
        axis->command_pending ? &axis->pending_command : &axis->command;
    const bool expired = (axis->command_pending || axis->command_live) &&
                         now >= command->valid_until;
    const bool adopt = axis->command_pending && !expired;
    if (expired) {
        /* Loss of authority is already known, even if the subsequent
         * stopping calculation fails without publishing a decision. */
        axis->fault = NX_ERROR_TIMEOUT;
        axis->command_expired = true;
    }
    nx_axis_output_t result = {.state =
                                   expired ? NX_AXIS_STOPPING : axis->state,
                               .fault = axis->fault,
                               .command_sequence = axis->command.sequence,
                               .sample_sequence = feedback->sequence,
                               .parameters_revision = p->revision,
                               .adopted_at = axis->output.adopted_at,
                               .reference_position_rad = feedback->position_rad,
                               .command_expired = axis->command_expired};
    if (adopt) {
        result.state = NX_AXIS_RUNNING;
        result.command_sequence = command->sequence;
        result.adopted_at = now;
    }

    const nx_axis_limits_t range = {
        .minimum_current_a =
            fmaxf(limits->minimum_current_a, -p->current_limit_a),
        .maximum_current_a =
            fminf(limits->maximum_current_a, p->current_limit_a)};
    float integral =
        axis->parameters_pending ? axis->pending_integral_a : axis->integral_a;
    if (result.state == NX_AXIS_READY ||
        (result.state == NX_AXIS_RUNNING && command->mode == NX_AXIS_CURRENT)) {
        if (result.state == NX_AXIS_RUNNING) {
            result.requested_current_a = command->current_a;
            result.current_a =
                bounded(command->current_a, range.minimum_current_a,
                        range.maximum_current_a);
        }
        axis->velocity_reference_rad_s = feedback->velocity_rad_s;
    } else {
        nx_result_t status =
            velocity_reference(axis, p, command, feedback, now, dt_s, &result);
        if (status != NX_SUCCESS) {
            return fail_axis(axis, status);
        }
        const float error =
            result.reference_velocity_rad_s - feedback->velocity_rad_s;
        const float feedforward = result.state == NX_AXIS_RUNNING
                                      ? command->current_a
                                      : p->stop_feedforward_a;
        status = calculate_current(p, &range, error, feedforward, dt_s,
                                   &integral, &result);
        if (status != NX_SUCCESS) {
            return fail_axis(axis, status);
        }
        axis->velocity_reference_rad_s = result.reference_velocity_rad_s;
        axis->last_error_rad_s = error;
        axis->last_feedforward_a = feedforward;
        axis->last_unsaturated_a = result.requested_current_a;
    }

    apply_parameters(axis);
    if (expired || axis->command_pending) {
        axis->settling = false;
    }
    if (adopt) {
        axis->command = *command;
        axis->trajectory = axis->pending_trajectory;
    }
    axis->command_pending = false;
    axis->command_live = result.state == NX_AXIS_RUNNING;
    axis->integral_a = integral;
    axis->last_step = now;
    axis->last_dt_s = dt_s;
    axis->feedback = *feedback;
    update_dwell(axis, &result, now);
    axis->state = result.state;
    axis->output = result;
    *out = result;
    return NX_SUCCESS;
}

nx_result_t nx_axis_request_stop(nx_axis_t* axis) {
    if (axis == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!axis->initialized || axis->state == NX_AXIS_DISABLED ||
        axis->state == NX_AXIS_FAULT) {
        return NX_ERROR_STATE;
    }
    if (axis->state == NX_AXIS_READY && !axis->command_pending) {
        return NX_SUCCESS;
    }
    if (axis->state == NX_AXIS_STOPPING || axis->state == NX_AXIS_HOLDING) {
        return NX_SUCCESS;
    }
    axis->command_pending = false;
    axis->command_live = false;
    axis->settling = false;
    axis->state = NX_AXIS_STOPPING;
    return NX_SUCCESS;
}

nx_result_t nx_axis_disable(nx_axis_t* axis) {
    if (axis == NULL || !axis->initialized) {
        return NX_ERROR_INVALID;
    }
    axis->state = NX_AXIS_DISABLED;
    axis->command_live = false;
    axis->command_pending = false;
    axis->settling = false;
    axis->output.state = NX_AXIS_DISABLED;
    axis->output.current_a = 0;
    return NX_SUCCESS;
}

nx_result_t nx_axis_clear_fault(nx_axis_t* axis) {
    if (axis == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!axis->initialized || axis->state != NX_AXIS_DISABLED) {
        return NX_ERROR_STATE;
    }
    axis->fault = NX_SUCCESS;
    axis->command_expired = false;
    axis->output.fault = NX_SUCCESS;
    axis->output.command_expired = false;
    return NX_SUCCESS;
}

static bool transfer_integral(const nx_axis_t* axis,
                              const nx_axis_parameters_t* p, float* integral) {
    const float error = axis->last_error_rad_s;
    const float proportional = p->velocity_kp * error;
    const float feedforward = axis->last_feedforward_a;
    if (!isfinite(proportional) ||
        fabsf(axis->output.current_a) > p->current_limit_a) {
        return false;
    }

    float target = axis->output.current_a;
    if (axis->tracked_sample_sequence == axis->output.sample_sequence) {
        /* Keep the correction already applied by back-calculation. */
        const float previous = axis->parameters.velocity_kp * error;
        target = previous + axis->integral_a + feedforward;
        *integral = axis->integral_a + (previous - proportional);
    } else {
        *integral = target - proportional - feedforward;
    }
    if (!isfinite(*integral) || fabsf(*integral) > p->integral_limit_a ||
        !isfinite(target)) {
        return false;
    }

    /* Invert and reconstruct in f32. Allow one target-scale epsilon per
     * addition/subtraction, so large cancelling terms cannot hide a jump. */
    const float rebuilt = proportional + *integral + feedforward;
    return isfinite(rebuilt) &&
           fabsf(rebuilt - target) <= 4 * FLT_EPSILON * fabsf(target);
}

nx_result_t nx_axis_stage_parameters(nx_axis_t* axis,
                                     const nx_axis_parameters_t* parameters) {
    if (!nx_control_disjoint(axis, sizeof(*axis), parameters,
                             sizeof(*parameters)) ||
        !valid_parameters(parameters)) {
        return NX_ERROR_INVALID;
    }
    if (!axis->initialized ||
        parameters->revision <= axis->parameters.revision ||
        axis->state == NX_AXIS_STOPPING || axis->state == NX_AXIS_HOLDING ||
        axis->state == NX_AXIS_FAULT) {
        return NX_ERROR_STATE;
    }
    if (axis->parameters_pending || axis->command_pending) {
        return NX_ERROR_BUSY;
    }
    if (axis->command_live && axis->command.mode == NX_AXIS_POSITION &&
        ((axis->command.position_rad < parameters->minimum_position_rad ||
          axis->command.position_rad > parameters->maximum_position_rad) ||
         axis->feedback.position_rad < parameters->minimum_position_rad ||
         axis->feedback.position_rad > parameters->maximum_position_rad ||
         (!axis->output.trajectory_complete &&
          (parameters->velocity_limit_rad_s !=
               axis->parameters.velocity_limit_rad_s ||
           parameters->acceleration_rad_s2 !=
               axis->parameters.acceleration_rad_s2)))) {
        return NX_ERROR_STATE;
    }
    float integral = 0;
    if (axis->command_live && axis->command.mode != NX_AXIS_CURRENT) {
        if (fabsf(axis->velocity_reference_rad_s) >
            parameters->velocity_limit_rad_s) {
            return NX_ERROR_STATE;
        }
        if (!transfer_integral(axis, parameters, &integral)) {
            return NX_ERROR_INVALID;
        }
    }
    axis->pending_parameters = *parameters;
    axis->pending_integral_a = integral;
    axis->parameters_pending = true;
    return NX_SUCCESS;
}

nx_result_t nx_axis_track_current(nx_axis_t* axis, uint32_t sample_sequence,
                                  float accepted_current_a, float dt_s) {
    if (axis == NULL || !isfinite(accepted_current_a) || !isfinite(dt_s) ||
        dt_s <= 0) {
        return NX_ERROR_INVALID;
    }
    if (axis->initialized && axis->parameters_pending) {
        return NX_ERROR_BUSY;
    }
    if (!axis->initialized ||
        (axis->state != NX_AXIS_RUNNING && axis->state != NX_AXIS_STOPPING &&
         axis->state != NX_AXIS_HOLDING) ||
        axis->output.state == NX_AXIS_READY || sample_sequence == 0 ||
        sample_sequence != axis->output.sample_sequence ||
        sample_sequence == axis->tracked_sample_sequence ||
        fabsf(dt_s - axis->last_dt_s) >
            1e-6F + 4 * FLT_EPSILON * axis->last_dt_s ||
        fabsf(accepted_current_a) > axis->parameters.current_limit_a) {
        return NX_ERROR_STATE;
    }
    /* A stop request can change state after a direct-current decision.
     * Only track a PI calculation that actually ran for this sample. */
    if (axis->output.state != NX_AXIS_RUNNING ||
        axis->command.mode != NX_AXIS_CURRENT) {
        const float correction =
            axis->parameters.tracking_rate_per_s * dt_s *
            (accepted_current_a - axis->last_unsaturated_a);
        const float integral = axis->integral_a + correction;
        if (!isfinite(correction) || !isfinite(integral)) {
            return NX_ERROR_EXHAUSTED;
        }
        axis->integral_a = bounded(integral, -axis->parameters.integral_limit_a,
                                   axis->parameters.integral_limit_a);
    }
    axis->tracked_sample_sequence = sample_sequence;
    return NX_SUCCESS;
}
