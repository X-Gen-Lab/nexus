/**
 * \file            motor.c
 * \brief           Explicit-time f32 sensored current control calculations
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-24
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/motor.h"
#include "../../residual_private.h"
#include "../../storage_private.h"
#include <float.h>
#include <math.h>

#define NX_MOTOR_PI         3.14159265358979323846f
#define NX_MOTOR_TWO_PI     6.28318530717958647692f
#define NX_MOTOR_INV_SQRT3  0.57735026918962576451f
#define NX_MOTOR_SQRT3_HALF 0.86602540378443864676f

/* Only changed values need provisional storage. A failed projection must
 * leave the completed cycle and its integrals observable. */
typedef struct {
    nx_motor_voltage_t plan;
    nx_motor_dq_t unclamped_integral_v;
    float dt_s;
} motor_cycle_t;

static float bounded(float value, float limit) {
    return value > limit ? limit : (value < -limit ? -limit : value);
}

static float wrap_angle(float angle) {
    float result = fmodf(angle, NX_MOTOR_TWO_PI);
    if (result >= NX_MOTOR_PI) {
        result -= NX_MOTOR_TWO_PI;
    } else if (result < -NX_MOTOR_PI) {
        result += NX_MOTOR_TWO_PI;
    }
    return result;
}

static bool finite_dq(nx_motor_dq_t value) {
    return isfinite(value.d) && isfinite(value.q);
}

/* Exact 48-bit square, in units of 2^(2*(exponent-24)). */
static uint64_t squared_significand(float x, int* exponent) {
    _Static_assert(FLT_RADIX == 2 && FLT_MANT_DIG == 24, "binary32 required");
    const uint32_t m = (uint32_t)(frexpf(x, exponent) * 0x1p24f);
    return (uint64_t)m * m;
}

/* A rounded norm can admit the next binary32 target above the circle. */
static bool within_current_limit(float d, float q, float limit) {
    const float x = fabsf(d);
    const float y = fabsf(q);
    const float high = x > y ? x : y;
    const float low = x > y ? y : x;
    if (high >= limit) {
        return high == limit && low == 0.0f;
    }
    if (low <= limit - high) {
        return true;
    }
    /* Here high > limit/2 and limit-high is exact. Align to high's square.
     * Limit is at most one exponent above high. Low exceeds one high ULP,
     * so its exponent trails high by at most 23. Subtract one before shifting
     * to test ceil(low^2) <= headroom without discarding a nonzero remainder.
     */
    int re, he, le;
    const uint64_t r2 = squared_significand(limit, &re);
    const uint64_t h2 = squared_significand(high, &he);
    const uint64_t l2 = squared_significand(low, &le);
    const uint64_t headroom = (r2 << (2 * (re - he))) - h2;
    return ((l2 - 1) >> (2 * (he - le))) < headroom;
}

/* The square root argument is in [1,2]. Scale outside the library call so
 * overflowing finite voltage pairs can fail without writing errno. */
static float voltage_norm(nx_motor_dq_t v) {
    const float x = fabsf(v.d);
    const float y = fabsf(v.q);
    const float high = x > y ? x : y;
    const float low = x > y ? y : x;
    if (low == 0.0f) {
        return high;
    }
    const float ratio = low / high;
    return high * sqrtf(1.0f + ratio * ratio);
}

static bool valid_config(const nx_motor_config_t* c) {
    return c != NULL && c->pole_pairs > 0 && c->pole_pairs <= 65535 &&
           c->clock_domain != 0 && c->clock_epoch != 0 &&
           c->nominal_period_us > 0 &&
           c->maximum_gap_us >= c->nominal_period_us &&
           isfinite(c->electrical_offset_rad) && isfinite(c->kp_d) &&
           c->kp_d >= 0 && isfinite(c->ki_d) && c->ki_d >= 0 &&
           isfinite(c->kp_q) && c->kp_q >= 0 && isfinite(c->ki_q) &&
           c->ki_q >= 0 && isfinite(c->current_limit_a) &&
           c->current_limit_a > 0 && isfinite(c->phase_current_limit_a) &&
           c->phase_current_limit_a > 0 &&
           isfinite(c->current_sum_tolerance_a) &&
           c->current_sum_tolerance_a >= 0 && isfinite(c->integral_limit_v) &&
           c->integral_limit_v > 0 && isfinite(c->minimum_bus_voltage_v) &&
           c->minimum_bus_voltage_v > 0 && isfinite(c->maximum_bus_voltage_v) &&
           c->maximum_bus_voltage_v > c->minimum_bus_voltage_v &&
           isfinite(c->maximum_modulation) && c->maximum_modulation > 0 &&
           c->maximum_modulation <= 1 && isfinite(c->minimum_duty) &&
           c->minimum_duty >= 0 && c->minimum_duty < 0.5f &&
           isfinite(c->anti_windup_per_s) && c->anti_windup_per_s >= 0;
}

nx_result_t nx_motor_clarke(const float phase_a[3], nx_motor_ab_t* out) {
    if (!nx_control_disjoint(phase_a, 3 * sizeof(float), out, sizeof(*out)) ||
        !isfinite(phase_a[0]) || !isfinite(phase_a[1]) ||
        !isfinite(phase_a[2])) {
        return NX_ERROR_INVALID;
    }
    const nx_motor_ab_t next = {
        (2.0f / 3.0f) * phase_a[0] - phase_a[1] / 3.0f - phase_a[2] / 3.0f,
        phase_a[1] * NX_MOTOR_INV_SQRT3 - phase_a[2] * NX_MOTOR_INV_SQRT3};
    if (!isfinite(next.alpha) || !isfinite(next.beta)) {
        return NX_ERROR_EXHAUSTED;
    }
    *out = next;
    return NX_SUCCESS;
}

nx_result_t nx_motor_park(nx_motor_ab_t stationary, float angle_rad,
                          nx_motor_dq_t* out) {
    if (out == NULL || !isfinite(stationary.alpha) ||
        !isfinite(stationary.beta) || !isfinite(angle_rad)) {
        return NX_ERROR_INVALID;
    }
    const float sine = sinf(angle_rad);
    const float cosine = cosf(angle_rad);
    const nx_motor_dq_t next = {
        cosine * stationary.alpha + sine * stationary.beta,
        cosine * stationary.beta - sine * stationary.alpha};
    if (!finite_dq(next)) {
        return NX_ERROR_EXHAUSTED;
    }
    *out = next;
    return NX_SUCCESS;
}

nx_result_t nx_motor_inverse_park(nx_motor_dq_t rotating, float angle_rad,
                                  nx_motor_ab_t* out) {
    if (out == NULL || !finite_dq(rotating) || !isfinite(angle_rad)) {
        return NX_ERROR_INVALID;
    }
    const float sine = sinf(angle_rad);
    const float cosine = cosf(angle_rad);
    const nx_motor_ab_t next = {cosine * rotating.d - sine * rotating.q,
                                sine * rotating.d + cosine * rotating.q};
    if (!isfinite(next.alpha) || !isfinite(next.beta)) {
        return NX_ERROR_EXHAUSTED;
    }
    *out = next;
    return NX_SUCCESS;
}

nx_result_t nx_motor_initialize(nx_motor_t* motor,
                                const nx_motor_config_t* config) {
    if (!nx_control_disjoint(motor, sizeof(*motor), config, sizeof(*config)) ||
        !valid_config(config)) {
        return NX_ERROR_INVALID;
    }
    if (motor->initialized) {
        return NX_ERROR_STATE;
    }
    *motor = (nx_motor_t){0};
    motor->config = *config;
    motor->initialized = true;
    return NX_SUCCESS;
}

static nx_result_t fault(nx_motor_t* motor, nx_result_t error) {
    if (motor->fault == NX_SUCCESS) {
        motor->fault = error;
    }
    motor->track_pending = false;
    return error;
}

static nx_result_t validate_sample(const nx_motor_t* motor,
                                   const nx_motor_sample_t* s,
                                   const nx_motor_reference_t* r) {
    const nx_motor_config_t* c = &motor->config;
    const uint64_t angle_distance = s->sample_time_us >= s->angle_time_us
                                        ? s->sample_time_us - s->angle_time_us
                                        : s->angle_time_us - s->sample_time_us;
    if (!s->valid || s->clock_domain != c->clock_domain ||
        s->clock_epoch != c->clock_epoch || s->sample_time_us == UINT64_MAX ||
        s->apply_time_us == UINT64_MAX ||
        s->observed_at_us < s->sample_time_us ||
        s->observed_at_us > s->apply_time_us ||
        s->angle_time_us > s->observed_at_us ||
        angle_distance > c->maximum_angle_age_us ||
        s->apply_time_us - s->angle_time_us > c->maximum_prediction_us) {
        return NX_ERROR_STATE;
    }
    if (motor->have_sample &&
        (motor->last_sequence == UINT64_MAX ||
         s->sequence != motor->last_sequence + 1 ||
         s->sample_time_us <= motor->last_sample_time_us ||
         s->apply_time_us <= motor->last_apply_time_us ||
         s->observed_at_us <= motor->last_observed_at_us)) {
        return NX_ERROR_STATE;
    }
    if (motor->have_sample &&
        s->sample_time_us - motor->last_sample_time_us > c->maximum_gap_us) {
        return NX_ERROR_TIMEOUT;
    }
    if (r->valid_until_us == UINT64_MAX ||
        r->valid_until_us <= s->apply_time_us) {
        return NX_ERROR_TIMEOUT;
    }
    if (!isfinite(s->mechanical_angle_rad) ||
        !isfinite(s->mechanical_velocity_rad_s) ||
        !isfinite(s->bus_voltage_v) ||
        s->bus_voltage_v < c->minimum_bus_voltage_v ||
        s->bus_voltage_v > c->maximum_bus_voltage_v || !isfinite(r->id_a) ||
        !isfinite(r->iq_a) ||
        !within_current_limit(r->id_a, r->iq_a, c->current_limit_a)) {
        return NX_ERROR_INVALID;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (!isfinite(s->phase_current_a[i]) ||
            fabsf(s->phase_current_a[i]) > c->phase_current_limit_a) {
            return NX_ERROR_INVALID;
        }
    }
    if (!nx_control_sum_within(s->phase_current_a,
                               c->current_sum_tolerance_a)) {
        return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}

static nx_result_t sample_angles(const nx_motor_config_t* c,
                                 const nx_motor_sample_t* s,
                                 nx_motor_voltage_t* out) {
    const float pairs = (float)c->pole_pairs;
    const float phase =
        pairs * wrap_angle(s->mechanical_angle_rad) + c->electrical_offset_rad;
    const float speed = pairs * s->mechanical_velocity_rad_s;
    /* validate_sample bounded both distances by uint32_t microseconds.
     * Keep absolute timestamps wide and narrow only their differences. */
    const float input_dt =
        s->sample_time_us >= s->angle_time_us
            ? (float)(uint32_t)(s->sample_time_us - s->angle_time_us) *
                  0.000001f
            : -(float)(uint32_t)(s->angle_time_us - s->sample_time_us) *
                  0.000001f;
    const float output_dt =
        (float)(uint32_t)(s->apply_time_us - s->angle_time_us) * 0.000001f;
    const float input_angle = phase + speed * input_dt;
    const float output_angle = phase + speed * output_dt;
    if (!isfinite(input_angle) || !isfinite(output_angle)) {
        return NX_ERROR_EXHAUSTED;
    }
    out->sample_electrical_angle_rad = wrap_angle(input_angle);
    out->output_electrical_angle_rad = wrap_angle(output_angle);
    return NX_SUCCESS;
}

static nx_result_t voltage_plan(const nx_motor_t* motor,
                                const nx_motor_sample_t* sample,
                                const nx_motor_reference_t* reference,
                                bool fixed_window, motor_cycle_t* cycle) {
    const nx_motor_config_t* c = &motor->config;
    nx_motor_voltage_t* out = &cycle->plan;
    const float dt = cycle->dt_s;
    const float error_d = reference->id_a - out->measured_current.d;
    const float error_q = reference->iq_a - out->measured_current.q;
    const float integral_d = motor->integral_d_v + c->ki_d * error_d * dt;
    const float integral_q = motor->integral_q_v + c->ki_q * error_q * dt;
    if (!isfinite(error_d) || !isfinite(error_q) || !isfinite(integral_d) ||
        !isfinite(integral_q)) {
        return NX_ERROR_EXHAUSTED;
    }
    const float limited_d = bounded(integral_d, c->integral_limit_v);
    const float limited_q = bounded(integral_q, c->integral_limit_v);
    out->requested_voltage.d = c->kp_d * error_d + limited_d;
    out->requested_voltage.q = c->kp_q * error_q + limited_q;
    if (!finite_dq(out->requested_voltage)) {
        return NX_ERROR_EXHAUSTED;
    }
    const float norm = voltage_norm(out->requested_voltage);
    if (!isfinite(norm)) {
        return NX_ERROR_EXHAUSTED;
    }
    const float window = fixed_window ? 1 - 2 * c->minimum_duty : 1;
    const float limit = sample->bus_voltage_v * NX_MOTOR_INV_SQRT3 *
                        c->maximum_modulation * window;
    if (!isfinite(limit) || limit <= 0) {
        return NX_ERROR_EXHAUSTED;
    }
    const float scale = norm > limit ? limit / norm : 1;
    out->limited = scale < 1;
    /* A subnormal scale can round up beyond the circle or disappear.
     * Normalize first only in that case. Otherwise applying the scale
     * directly preserves even a tiny representable orthogonal component. */
    if (scale < FLT_MIN) {
        out->planned_voltage.d = (out->requested_voltage.d / norm) * limit;
        out->planned_voltage.q = (out->requested_voltage.q / norm) * limit;
    } else {
        out->planned_voltage.d = out->requested_voltage.d * scale;
        out->planned_voltage.q = out->requested_voltage.q * scale;
    }
    const float correction = c->anti_windup_per_s * dt;
    const float corrected_d =
        limited_d +
        correction * (out->planned_voltage.d - out->requested_voltage.d);
    const float corrected_q =
        limited_q +
        correction * (out->planned_voltage.q - out->requested_voltage.q);
    if (!isfinite(correction) || !isfinite(corrected_d) ||
        !isfinite(corrected_q)) {
        return NX_ERROR_EXHAUSTED;
    }
    cycle->unclamped_integral_v = (nx_motor_dq_t){corrected_d, corrected_q};
    return NX_SUCCESS;
}

/** \brief Validate external storage before reading or updating state. */
static nx_result_t admit_step(nx_motor_t* motor,
                              const nx_motor_sample_t* sample,
                              const nx_motor_reference_t* reference,
                              const void* out, size_t out_bytes) {
    if (!nx_control_span(motor, sizeof(*motor), _Alignof(nx_motor_t)) ||
        !nx_control_span(sample, sizeof(*sample),
                         _Alignof(nx_motor_sample_t)) ||
        !nx_control_span(reference, sizeof(*reference),
                         _Alignof(nx_motor_reference_t)) ||
        !nx_control_span(out, out_bytes, _Alignof(nx_motor_voltage_t)) ||
        nx_control_overlap(motor, sizeof(*motor), sample, sizeof(*sample)) ||
        nx_control_overlap(motor, sizeof(*motor), reference,
                           sizeof(*reference)) ||
        nx_control_overlap(motor, sizeof(*motor), out, out_bytes) ||
        nx_control_overlap(sample, sizeof(*sample), out, out_bytes) ||
        nx_control_overlap(reference, sizeof(*reference), out, out_bytes)) {
        return NX_ERROR_INVALID;
    }
    if (!motor->initialized || motor->fault != NX_SUCCESS) {
        return NX_ERROR_STATE;
    }
    nx_result_t result = validate_sample(motor, sample, reference);
    return result == NX_SUCCESS ? NX_SUCCESS : fault(motor, result);
}

/** \brief Advance only a private transaction, shared by both public modes. */
static nx_result_t compute_voltage(const nx_motor_t* motor,
                                   const nx_motor_sample_t* sample,
                                   const nx_motor_reference_t* reference,
                                   bool fixed_window, motor_cycle_t* cycle) {
    nx_motor_voltage_t* plan = &cycle->plan;
    const uint32_t elapsed =
        motor->have_sample
            ? (uint32_t)(sample->sample_time_us - motor->last_sample_time_us)
            : motor->config.nominal_period_us;
    cycle->dt_s = (float)elapsed * 0.000001f;
    plan->sequence = sample->sequence;
    nx_result_t result = sample_angles(&motor->config, sample, plan);
    nx_motor_ab_t current;
    if (result == NX_SUCCESS) {
        result = nx_motor_clarke(sample->phase_current_a, &current);
    }
    if (result == NX_SUCCESS) {
        result = nx_motor_park(current, plan->sample_electrical_angle_rad,
                               &plan->measured_current);
    }
    if (result == NX_SUCCESS) {
        result = voltage_plan(motor, sample, reference, fixed_window, cycle);
    }
    return result;
}

static void publish_cycle(nx_motor_t* motor, const nx_motor_sample_t* sample,
                          const motor_cycle_t* cycle) {
    const float limit = motor->config.integral_limit_v;
    motor->unclamped_integral_v = cycle->unclamped_integral_v;
    motor->integral_d_v = bounded(cycle->unclamped_integral_v.d, limit);
    motor->integral_q_v = bounded(cycle->unclamped_integral_v.q, limit);
    motor->last_dt_s = cycle->dt_s;
    motor->last_planned_voltage = cycle->plan.planned_voltage;
    motor->last_sample_time_us = sample->sample_time_us;
    motor->last_observed_at_us = sample->observed_at_us;
    motor->last_apply_time_us = sample->apply_time_us;
    motor->last_sequence = sample->sequence;
    motor->have_sample = true;
    motor->track_pending = true;
}

nx_result_t nx_motor_voltage_step(nx_motor_t* motor,
                                  const nx_motor_sample_t* sample,
                                  const nx_motor_reference_t* reference,
                                  nx_motor_voltage_t* out) {
    nx_result_t result =
        admit_step(motor, sample, reference, out, sizeof(*out));
    if (result != NX_SUCCESS) {
        return result;
    }
    motor_cycle_t cycle = {0};
    result = compute_voltage(motor, sample, reference, false, &cycle);
    if (result != NX_SUCCESS) {
        return fault(motor, result);
    }
    publish_cycle(motor, sample, &cycle);
    *out = cycle.plan;
    return NX_SUCCESS;
}

nx_result_t nx_motor_step(nx_motor_t* motor, const nx_motor_sample_t* sample,
                          const nx_motor_reference_t* reference,
                          nx_motor_output_t* out) {
    nx_result_t result =
        admit_step(motor, sample, reference, out, sizeof(*out));
    if (result != NX_SUCCESS) {
        return result;
    }
    motor_cycle_t cycle = {0};
    result = compute_voltage(motor, sample, reference, true, &cycle);
    if (result != NX_SUCCESS) {
        return fault(motor, result);
    }
    const nx_motor_voltage_t* decision = &cycle.plan;
    nx_motor_ab_t voltage;
    result =
        nx_motor_inverse_park(decision->planned_voltage,
                              decision->output_electrical_angle_rad, &voltage);
    if (result != NX_SUCCESS) {
        return fault(motor, result);
    }
    nx_motor_output_t plan = {
        .measured_current = decision->measured_current,
        .requested_voltage = decision->requested_voltage,
        .planned_voltage = decision->planned_voltage,
        .sample_electrical_angle_rad = decision->sample_electrical_angle_rad,
        .output_electrical_angle_rad = decision->output_electrical_angle_rad,
        .sequence = decision->sequence,
        .limited = decision->limited};
    const float phase[3] = {
        voltage.alpha,
        -0.5f * voltage.alpha + NX_MOTOR_SQRT3_HALF * voltage.beta,
        -0.5f * voltage.alpha - NX_MOTOR_SQRT3_HALF * voltage.beta};
    const float maximum = fmaxf(phase[0], fmaxf(phase[1], phase[2]));
    const float minimum = fminf(phase[0], fminf(phase[1], phase[2]));
    const float common = 0.5f * maximum + 0.5f * minimum;
    for (size_t i = 0; i < 3; ++i) {
        const float duty = 0.5f + (phase[i] - common) / sample->bus_voltage_v;
        if (!isfinite(duty)) {
            return fault(motor, NX_ERROR_EXHAUSTED);
        }
        plan.duty[i] = fminf(fmaxf(duty, motor->config.minimum_duty),
                             1 - motor->config.minimum_duty);
    }
    publish_cycle(motor, sample, &cycle);
    *out = plan;
    return NX_SUCCESS;
}

nx_result_t nx_motor_track_voltage(nx_motor_t* motor, uint64_t sequence,
                                   nx_motor_dq_t planned_voltage) {
    if (motor == NULL || !finite_dq(planned_voltage)) {
        return NX_ERROR_INVALID;
    }
    if (!motor->initialized || motor->fault != NX_SUCCESS ||
        !motor->track_pending || sequence != motor->last_sequence) {
        return NX_ERROR_STATE;
    }
    const float rate = motor->config.anti_windup_per_s * motor->last_dt_s;
    const float integral_d =
        motor->unclamped_integral_v.d +
        rate * (planned_voltage.d - motor->last_planned_voltage.d);
    const float integral_q =
        motor->unclamped_integral_v.q +
        rate * (planned_voltage.q - motor->last_planned_voltage.q);
    if (!isfinite(integral_d) || !isfinite(integral_q)) {
        return fault(motor, NX_ERROR_EXHAUSTED);
    }
    motor->integral_d_v = bounded(integral_d, motor->config.integral_limit_v);
    motor->integral_q_v = bounded(integral_q, motor->config.integral_limit_v);
    motor->last_planned_voltage = planned_voltage;
    motor->track_pending = false;
    return NX_SUCCESS;
}

nx_result_t nx_motor_latch_fault(nx_motor_t* motor, nx_result_t reason) {
    if (motor == NULL || reason == NX_SUCCESS) {
        return NX_ERROR_INVALID;
    }
    if (!motor->initialized) {
        return NX_ERROR_STATE;
    }
    (void)fault(motor, reason);
    return NX_SUCCESS;
}

nx_result_t nx_motor_clear_fault(nx_motor_t* motor) {
    if (motor == NULL || !motor->initialized) {
        return NX_ERROR_STATE;
    }
    const nx_motor_t next = {.config = motor->config, .initialized = true};
    *motor = next;
    return NX_SUCCESS;
}

nx_result_t nx_motor_offset_begin(nx_motor_offset_t* calibration,
                                  uint32_t required_samples,
                                  float maximum_span) {
    if (calibration == NULL || required_samples == 0 ||
        required_samples > 65535 || !isfinite(maximum_span) ||
        maximum_span < 0) {
        return NX_ERROR_INVALID;
    }
    const nx_motor_offset_t next = {.maximum_span = maximum_span,
                                    .required_samples = required_samples,
                                    .initialized = true};
    *calibration = next;
    return NX_SUCCESS;
}

nx_result_t nx_motor_offset_add(nx_motor_offset_t* calibration,
                                const float raw[3]) {
    _Static_assert(DBL_MANT_DIG >= 53 && DBL_MAX_EXP >= FLT_MAX_EXP + 16,
                   "offset accumulation requires binary64 range and precision");
    if (!nx_control_disjoint(calibration, sizeof(*calibration), raw,
                             3 * sizeof(float))) {
        return NX_ERROR_INVALID;
    }
    if (!calibration->initialized || calibration->rejected ||
        calibration->count >= calibration->required_samples) {
        return NX_ERROR_STATE;
    }
    nx_motor_offset_t next = *calibration;
    for (size_t i = 0; i < 3; ++i) {
        if (!isfinite(raw[i])) {
            calibration->rejected = true;
            return NX_ERROR_INVALID;
        }
        if (next.count == 0) {
            next.minimum[i] = raw[i];
            next.maximum[i] = raw[i];
        } else {
            next.minimum[i] = fminf(next.minimum[i], raw[i]);
            next.maximum[i] = fmaxf(next.maximum[i], raw[i]);
            const float span = next.maximum[i] - next.minimum[i];
            if (!isfinite(span) || span > next.maximum_span ||
                (span == next.maximum_span &&
                 nx_control_residual(next.maximum[i], -next.minimum[i], span) >
                     0)) {
                calibration->rejected = true;
                return NX_ERROR_STATE;
            }
        }
        /* Keep small late changes even when a single incremental correction
         * would round away at the current mean. This runs only in calibration.
         */
        next.sum[i] += raw[i];
        next.mean[i] = (float)(next.sum[i] / (next.count + 1));
        if (!isfinite(next.mean[i])) {
            calibration->rejected = true;
            return NX_ERROR_EXHAUSTED;
        }
    }
    ++next.count;
    *calibration = next;
    return NX_SUCCESS;
}

nx_result_t nx_motor_offset_finish(const nx_motor_offset_t* calibration,
                                   float offsets[3]) {
    if (!nx_control_disjoint(calibration, sizeof(*calibration), offsets,
                             3 * sizeof(float))) {
        return NX_ERROR_INVALID;
    }
    if (!calibration->initialized || calibration->rejected) {
        return NX_ERROR_STATE;
    }
    if (calibration->count != calibration->required_samples) {
        return NX_ERROR_BUSY;
    }
    for (size_t i = 0; i < 3; ++i) {
        offsets[i] = calibration->mean[i];
    }
    return NX_SUCCESS;
}
