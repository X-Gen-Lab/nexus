/**
 * \file            motor_control_test.cpp
 * \brief           Real C sensored control, timing and calibration contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-24
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/motor.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>

namespace {
constexpr float pi = 3.14159265358979323846F;

nx_motor_config_t config() {
    nx_motor_config_t c = {};
    c.pole_pairs = 2;
    c.clock_domain = 1;
    c.clock_epoch = 4;
    c.nominal_period_us = 50;
    c.maximum_gap_us = 100;
    c.maximum_angle_age_us = 20;
    c.maximum_prediction_us = 100;
    c.kp_d = 1;
    c.ki_d = 100;
    c.kp_q = 1;
    c.ki_q = 100;
    c.current_limit_a = 10;
    c.phase_current_limit_a = 20;
    c.current_sum_tolerance_a = 0.1F;
    c.integral_limit_v = 24;
    c.minimum_bus_voltage_v = 6;
    c.maximum_bus_voltage_v = 60;
    c.maximum_modulation = 0.9F;
    c.minimum_duty = 0.05F;
    c.anti_windup_per_s = 1000;
    return c;
}

nx_motor_sample_t sample() {
    nx_motor_sample_t s = {};
    s.bus_voltage_v = 24;
    s.sample_time_us = 1000;
    s.angle_time_us = 1000;
    s.observed_at_us = 1000;
    s.apply_time_us = 1050;
    s.clock_domain = 1;
    s.clock_epoch = 4;
    s.valid = true;
    return s;
}

nx_motor_reference_t reference() {
    nx_motor_reference_t r = {};
    r.iq_a = 2;
    r.valid_until_us = 100000;
    return r;
}

TEST(MotorMath, AmplitudeInvariantClarkeAndParkHaveExplicitSigns) {
    const float currents[] = {0, -1.7320508075688772F, 1.7320508075688772F};
    nx_motor_ab_t ab = {};
    ASSERT_EQ(nx_motor_clarke(currents, &ab), NX_SUCCESS);
    EXPECT_FLOAT_EQ(ab.alpha, 0);
    EXPECT_NEAR(ab.beta, -2, 1e-6F);
    nx_motor_dq_t dq = {};
    ASSERT_EQ(nx_motor_park(ab, pi / 2, &dq), NX_SUCCESS);
    EXPECT_NEAR(dq.d, -2, 1e-6F);
    EXPECT_NEAR(dq.q, 0, 1e-6F);
    nx_motor_ab_t roundtrip = {};
    ASSERT_EQ(nx_motor_inverse_park(dq, pi / 2, &roundtrip), NX_SUCCESS);
    EXPECT_NEAR(roundtrip.alpha, ab.alpha, 1e-6F);
    EXPECT_NEAR(roundtrip.beta, ab.beta, 1e-6F);
}

TEST(MotorMath, NonfiniteTransformNeverChangesOutput) {
    nx_motor_dq_t out = {7, 8};
    const nx_motor_ab_t ab = {std::numeric_limits<float>::infinity(), 2};
    EXPECT_EQ(nx_motor_park(ab, 0, &out), NX_ERROR_INVALID);
    EXPECT_FLOAT_EQ(out.d, 7);
    EXPECT_FLOAT_EQ(out.q, 8);
}

TEST(MotorMath, AllSectorsMatchIndependentDoublePhasors) {
    constexpr double turn = 6.28318530717958647692;
    const auto phase_b = std::polar(1.0, turn / 3);
    const auto phase_c = std::conj(phase_b);
    const auto check = [](float actual, double expected) {
        EXPECT_NEAR(actual, expected, 1e-5 * std::max(1.0, std::abs(expected)));
    };
    for (int sector = -6; sector <= 6; ++sector) {
        const float angle = static_cast<float>(sector * turn / 6);
        const auto rotor = std::polar(1.0, static_cast<double>(angle));
        const float phases[][3] = {{1, -0.5F, -0.5F},
                                   {0.75F, -1, 0.25F},
                                   {0.75F, 0.25F, -1},
                                   {1, 1, 1},
                                   {0, 0, 0}};
        for (const auto& abc : phases) {
            const auto vector =
                (2.0 / 3.0) * (double(abc[0]) + double(abc[1]) * phase_b +
                               double(abc[2]) * phase_c);
            nx_motor_ab_t stationary{};
            ASSERT_EQ(nx_motor_clarke(abc, &stationary), NX_SUCCESS);
            check(stationary.alpha, vector.real());
            check(stationary.beta, vector.imag());
            nx_motor_dq_t rotating{};
            ASSERT_EQ(nx_motor_park(stationary, angle, &rotating), NX_SUCCESS);
            const auto expected = vector * std::conj(rotor);
            check(rotating.d, expected.real());
            check(rotating.q, expected.imag());
            ASSERT_EQ(nx_motor_inverse_park(rotating, angle, &stationary),
                      NX_SUCCESS);
            check(stationary.alpha, vector.real());
            check(stationary.beta, vector.imag());
        }
    }
}

TEST(Motor, RejectedConfigurationDoesNotModifyState) {
    nx_motor_t motor = {};
    const nx_motor_t before = motor;
    auto c = config();
    c.minimum_duty = 0.5F;
    EXPECT_EQ(nx_motor_initialize(&motor, &c), NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(&motor, &before, sizeof(motor)), 0);
    c = config();
    c.maximum_gap_us = c.nominal_period_us - 1;
    EXPECT_EQ(nx_motor_initialize(&motor, &c), NX_ERROR_INVALID);
}

TEST(Motor, RealFocProducesCompletePlannedDutiesWithoutHardware) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    EXPECT_FLOAT_EQ(out.measured_current.d, 0);
    EXPECT_FLOAT_EQ(out.measured_current.q, 0);
    EXPECT_NEAR(out.requested_voltage.q, 2.01F, 1e-6F);
    EXPECT_GT(out.duty[1], out.duty[0]);
    EXPECT_GT(out.duty[0], out.duty[2]);
    EXPECT_FALSE(out.limited);
    for (const float duty : out.duty) {
        EXPECT_GE(duty, c.minimum_duty);
        EXPECT_LE(duty, 1 - c.minimum_duty);
    }
}

TEST(Motor, VoltageOnlyDecisionPreservesNumericsWithoutChoosingDuty) {
    nx_motor_t motor = {}, legacy = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_initialize(&legacy, &c), NX_SUCCESS);
    const auto s = sample();
    const auto r = reference();
    nx_motor_voltage_t voltage = {};
    nx_motor_output_t output = {};
    ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &voltage), NX_SUCCESS);
    ASSERT_EQ(nx_motor_step(&legacy, &s, &r, &output), NX_SUCCESS);
    EXPECT_FLOAT_EQ(voltage.measured_current.q, output.measured_current.q);
    EXPECT_FLOAT_EQ(voltage.requested_voltage.q, output.requested_voltage.q);
    EXPECT_FLOAT_EQ(voltage.planned_voltage.q, output.planned_voltage.q);
    EXPECT_EQ(voltage.sequence, output.sequence);
    EXPECT_EQ(nx_motor_track_voltage(&motor, voltage.sequence,
                                     voltage.planned_voltage),
              NX_SUCCESS);
    EXPECT_EQ(nx_motor_track_voltage(&motor, voltage.sequence,
                                     voltage.planned_voltage),
              NX_ERROR_STATE);
}

TEST(Motor, VoltageOnlyFailureLeavesOutputAndIntegratorsUnchanged) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    const auto r = reference();
    nx_motor_voltage_t voltage = {};
    voltage.sequence = 91;
    s.valid = false;
    EXPECT_EQ(nx_motor_voltage_step(&motor, &s, &r, &voltage), NX_ERROR_STATE);
    EXPECT_EQ(voltage.sequence, 91U);
    EXPECT_FLOAT_EQ(motor.integral_d_v, 0);
    EXPECT_FLOAT_EQ(motor.integral_q_v, 0);
}

TEST(Motor, VoltageOnlyLeavesSamplingWindowToSelectedModulator) {
    nx_motor_t motor = {}, legacy = {};
    auto c = config();
    c.minimum_duty = 0.2F;
    c.kp_q = 100;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_initialize(&legacy, &c), NX_SUCCESS);
    const auto s = sample();
    const auto r = reference();
    nx_motor_voltage_t voltage = {};
    nx_motor_output_t fixed = {};
    ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &voltage), NX_SUCCESS);
    ASSERT_EQ(nx_motor_step(&legacy, &s, &r, &fixed), NX_SUCCESS);
    const float linear_limit = 24 * 0.5773502691896258F * 0.9F;
    EXPECT_NEAR(voltage.planned_voltage.q, linear_limit, 1e-5F);
    EXPECT_NEAR(fixed.planned_voltage.q, linear_limit * 0.6F, 1e-5F);
}

TEST(Motor, SamplingAndPlannedOutputUseDifferentPredictedAngles) {
    nx_motor_t motor = {};
    auto c = config();
    c.pole_pairs = 1;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    s.mechanical_angle_rad = 0.5F;
    s.mechanical_velocity_rad_s = 2000;
    auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    EXPECT_NEAR(out.sample_electrical_angle_rad, 0.5F, 1e-6F);
    EXPECT_NEAR(out.output_electrical_angle_rad, 0.6F, 1e-6F);
}

TEST(Motor, AngleAcquiredAfterSamplingCanProjectBackFromKnownObservation) {
    nx_motor_t motor = {};
    auto c = config();
    c.pole_pairs = 1;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    s.angle_time_us = 1020;
    s.observed_at_us = 1020;
    s.mechanical_angle_rad = 0.54F;
    s.mechanical_velocity_rad_s = 2000;
    const auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    EXPECT_NEAR(out.sample_electrical_angle_rad, 0.5F, 1e-6F);
    EXPECT_NEAR(out.output_electrical_angle_rad, 0.6F, 1e-6F);
}

TEST(Motor, SignedProjectionMatchesDoubleAnglesAcrossWrapAndLateReads) {
    const auto r = reference();
    for (auto pairs : {1U, 2U, 7U}) {
        auto c = config();
        c.pole_pairs = pairs;
        c.electrical_offset_rad = -3;
        c.maximum_angle_age_us = c.maximum_prediction_us = 1500;
        for (float angle : {-9.424777F, -pi, 0.5F, pi, 9.424777F}) {
            for (float speed : {-2000.0F, 2000.0F}) {
                for (uint64_t at : {1500U, 2999U, 3000U, 3001U, 4500U}) {
                    nx_motor_t motor{};
                    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
                    auto s = sample();
                    s.mechanical_angle_rad = angle;
                    s.mechanical_velocity_rad_s = speed;
                    s.sample_time_us = 3000;
                    s.angle_time_us = at;
                    s.observed_at_us = std::max(s.sample_time_us, at);
                    s.apply_time_us = at + 1500;
                    nx_motor_voltage_t plan{};
                    ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &plan),
                              NX_SUCCESS);
                    const auto check = [&](uint64_t when, float actual) {
                        const double dt = (double(when) - double(at)) * 1e-6;
                        const double expected = pairs * (angle + speed * dt) +
                                                c.electrical_offset_rad;
                        const double delta = expected - actual;
                        EXPECT_NEAR(
                            std::atan2(std::sin(delta), std::cos(delta)), 0,
                            1e-5);
                    };
                    check(s.sample_time_us, plan.sample_electrical_angle_rad);
                    check(s.apply_time_us, plan.output_electrical_angle_rad);
                }
            }
        }
    }
}

TEST(Motor, ObservationCannotPrecedeSamplingOrFollowThePlannedOutput) {
    for (int which = 0; which < 2; ++which) {
        nx_motor_t motor = {};
        const auto c = config();
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        auto s = sample();
        /* Keep the angle valid when only the sample is in the future. */
        s.angle_time_us = s.sample_time_us - 1;
        s.observed_at_us =
            which == 0 ? s.sample_time_us - 1 : s.apply_time_us + 1;
        const auto r = reference();
        nx_motor_output_t out = {};
        EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_ERROR_STATE);
        EXPECT_FALSE(motor.have_sample);
    }
}

TEST(Motor, WideTimestampsAreBoundedBeforeConvertingElapsedMicroseconds) {
    auto c = config();
    c.maximum_gap_us = UINT32_MAX;
    auto s = sample();
    auto r = reference();
    r.iq_a = 0;
    r.valid_until_us = UINT64_MAX - 1;
    nx_motor_t motor{};
    nx_motor_voltage_t plan{};
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    s.sample_time_us = uint64_t{1} << 55;
    for (const uint64_t gap :
         {uint64_t{0}, uint64_t{UINT32_MAX}, uint64_t{UINT32_MAX} + 1}) {
        s.sample_time_us += gap;
        s.angle_time_us = s.sample_time_us - 10;
        s.observed_at_us = s.sample_time_us;
        s.apply_time_us = s.sample_time_us + 50;
        s.mechanical_velocity_rad_s = 1000;
        const auto result = nx_motor_voltage_step(&motor, &s, &r, &plan);
        if (gap > UINT32_MAX) {
            EXPECT_EQ(result, NX_ERROR_TIMEOUT);
            EXPECT_EQ(motor.fault, NX_ERROR_TIMEOUT);
            EXPECT_EQ(motor.last_sequence, 1u);
            EXPECT_EQ(plan.sequence, 1u);
        } else {
            ASSERT_EQ(result, NX_SUCCESS);
            const auto dt = gap == 0 ? c.nominal_period_us : gap;
            EXPECT_FLOAT_EQ(motor.last_dt_s, static_cast<float>(dt) * 1e-6F);
            EXPECT_NEAR(plan.sample_electrical_angle_rad, 0.02, 1e-6);
            EXPECT_NEAR(plan.output_electrical_angle_rad, 0.12, 1e-6);
        }
        ++s.sequence;
    }
}

TEST(Motor, EachAcceptedCycleNeedsALaterPlannedBoundary) {
    const auto c = config();
    const auto r = reference();
    for (uint64_t next : {1099U, 1100U, 1101U}) {
        nx_motor_t motor{};
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        auto s = sample();
        s.apply_time_us = 1100;
        nx_motor_voltage_t plan{};
        ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &plan), NX_SUCCESS);
        const auto previous = plan;
        const float integral = motor.integral_q_v;
        ++s.sequence;
        s.sample_time_us = s.angle_time_us = s.observed_at_us = 1050;
        s.apply_time_us = next;
        const auto result = nx_motor_voltage_step(&motor, &s, &r, &plan);
        if (next == 1101U) {
            EXPECT_EQ(result, NX_SUCCESS);
            EXPECT_EQ(plan.sequence, 1U);
        } else {
            EXPECT_EQ(result, NX_ERROR_STATE);
            EXPECT_EQ(motor.fault, NX_ERROR_STATE);
            EXPECT_EQ(motor.last_sequence, 0U);
            EXPECT_FLOAT_EQ(motor.integral_q_v, integral);
            EXPECT_EQ(std::memcmp(&plan, &previous, sizeof(plan)), 0);
        }
    }
}

TEST(Motor, IncreasingSampleTimestampCannotHideRegressingObservationClock) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    s.apply_time_us = 1100;
    s.observed_at_us = 1060;
    const auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    s.sequence = 1;
    s.sample_time_us = 1050;
    s.angle_time_us = 1050;
    s.observed_at_us = 1050;
    s.apply_time_us = 1101;
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_ERROR_STATE);
    EXPECT_EQ(motor.last_sequence, 0);
}

TEST(Motor, ExactCircleKeepsTinyOrthogonalCurrentAtTheBoundary) {
    const float tiny = std::numeric_limits<float>::denorm_min();
    const float inside = std::nextafter(1.0F, 0.0F);
    struct Trial {
        float limit;
        float d;
        float q;
        nx_result_t expected;
    };
    /* inside = 1-2^-24 leaves 2^-23-2^-48 for the smaller square.
     * In subnormal units, 2^2+2^2 < 3^2 but 3^2+1^2 > 3^2. */
    const Trial trials[] = {
        {1, 1, 0, NX_SUCCESS},
        {1, -1, tiny, NX_ERROR_INVALID},
        {1, 0, std::nextafter(1.0F, 2.0F), NX_ERROR_INVALID},
        {1, inside, std::nextafter(0x1p-24F, 1.0F), NX_SUCCESS},
        {1, inside, 0x1p-12F, NX_SUCCESS},
        {1, 0x1p-11F, -inside, NX_ERROR_INVALID},
        {3 * tiny, 2 * tiny, 2 * tiny, NX_SUCCESS},
        {3 * tiny, tiny, -3 * tiny, NX_ERROR_INVALID},
    };
    for (const auto& trial : trials) {
        nx_motor_t motor{};
        auto c = config();
        c.current_limit_a = trial.limit;
        c.ki_d = c.ki_q = c.kp_d = c.kp_q = 0;
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        auto r = reference();
        r.id_a = trial.d;
        r.iq_a = trial.q;
        const auto s = sample();
        nx_motor_voltage_t out{};
        EXPECT_EQ(nx_motor_voltage_step(&motor, &s, &r, &out), trial.expected)
            << trial.d << ", " << trial.q;
        EXPECT_EQ(motor.fault, trial.expected);
        EXPECT_EQ(motor.have_sample, trial.expected == NX_SUCCESS);
    }
}

TEST(Motor, RoundedAwayPhaseResidualStillCountsAgainstTolerance) {
    constexpr float residual = 0x1p-25F;
    for (const float sign : {-1.0F, 1.0F}) {
        for (const float first : {-1.0F, 1.0F}) {
            for (const float tolerance :
                 {0.0F, std::nextafter(residual, 0.0F), residual,
                  std::nextafter(residual, 1.0F)}) {
                nx_motor_t motor{};
                auto c = config();
                c.current_sum_tolerance_a = tolerance;
                ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
                const auto r = reference();
                auto s = sample();
                s.phase_current_a[0] = first;
                s.phase_current_a[1] = sign * residual;
                s.phase_current_a[2] = -first;
                nx_motor_voltage_t out{};
                const auto expected =
                    tolerance < residual ? NX_ERROR_INVALID : NX_SUCCESS;
                EXPECT_EQ(nx_motor_voltage_step(&motor, &s, &r, &out),
                          expected);
                EXPECT_EQ(motor.fault, expected);
                EXPECT_EQ(motor.have_sample, expected == NX_SUCCESS);
            }
        }
    }
}

TEST(Motor, ExtremeVoltageRatiosPreserveRepresentableLimitingDirection) {
    auto c = config();
    c.kp_d = 1e36F;
    c.ki_d = c.ki_q = 0;
    c.anti_windup_per_s = 0;
    c.minimum_bus_voltage_v = 1e-15F;
    c.maximum_modulation = 1;
    c.minimum_duty = 0;
    auto s = sample();
    s.bus_voltage_v = 1e-12F;
    const nx_motor_reference_t r{1, 0, 2000};
    nx_motor_t motor{};
    nx_motor_voltage_t out{};
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &out), NX_SUCCESS);
    ASSERT_TRUE(out.limited);
    EXPECT_NEAR(out.planned_voltage.d, s.bus_voltage_v / std::sqrt(3.0), 1e-18);
    nx_motor_t fixed{};
    nx_motor_output_t duty{};
    ASSERT_EQ(nx_motor_initialize(&fixed, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_step(&fixed, &s, &r, &duty), NX_SUCCESS);
    EXPECT_NEAR(duty.duty[0], 0.5 + std::sqrt(3.0) / 4, 1e-6);
    EXPECT_NEAR(duty.duty[1], 0.5 - std::sqrt(3.0) / 4, 1e-6);
    EXPECT_FLOAT_EQ(duty.duty[1], duty.duty[2]);

    /* A nonzero subnormal scale rounded upward would exceed the circle. */
    c.kp_d = 1e37F;
    s.bus_voltage_v = 1.4e-8F;
    nx_motor_t subnormal{};
    ASSERT_EQ(nx_motor_initialize(&subnormal, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_voltage_step(&subnormal, &s, &r, &out), NX_SUCCESS);
    ASSERT_TRUE(out.limited);
    EXPECT_NEAR(out.planned_voltage.d, s.bus_voltage_v / std::sqrt(3.0), 1e-14);

    /* Normalizing the entire vector first loses a representable minor axis
     * when the ratio of the two requested components underflows. */
    c.maximum_bus_voltage_v = 1e38F;
    c.kp_d = 1e-10F;
    c.kp_q = 1e38F;
    s.bus_voltage_v = c.maximum_bus_voltage_v;
    const nx_motor_reference_t diagonal{1, 1, 2000};
    nx_motor_t second{};
    ASSERT_EQ(nx_motor_initialize(&second, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_voltage_step(&second, &s, &diagonal, &out), NX_SUCCESS);
    ASSERT_TRUE(out.limited);
    EXPECT_NEAR(out.planned_voltage.d, c.kp_d / std::sqrt(3.0), 1e-16);
    EXPECT_NEAR(out.planned_voltage.q, c.kp_q / std::sqrt(3.0), 1e32);
}

TEST(Motor, VectorLimitKeepsDirectionAndFeedsBackToIntegrators) {
    nx_motor_t motor = {};
    auto c = config();
    c.kp_d = 10;
    c.kp_q = 10;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    const auto s = sample();
    auto r = reference();
    r.id_a = 3;
    r.iq_a = 4;
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    ASSERT_TRUE(out.limited);
    EXPECT_NEAR(out.planned_voltage.d / out.planned_voltage.q, 0.75F, 1e-6F);
    const float bound = s.bus_voltage_v * c.maximum_modulation *
                        (1 - 2 * c.minimum_duty) / std::sqrt(3.0F);
    EXPECT_NEAR(std::hypot(out.planned_voltage.d, out.planned_voltage.q), bound,
                1e-5F);
    EXPECT_LT(motor.integral_d_v, 0);
    EXPECT_LT(motor.integral_q_v, 0);
}

TEST(Motor, ActualQuantizedVoltageTrackingRequiresCurrentCycleAndOnlyOnce) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    const auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    const auto before = motor;
    EXPECT_EQ(nx_motor_track_voltage(&motor, 9, out.planned_voltage),
              NX_ERROR_STATE);
    EXPECT_EQ(std::memcmp(&motor, &before, sizeof(motor)), 0);
    nx_motor_dq_t quantized = out.planned_voltage;
    quantized.q -= 0.2F;
    ASSERT_EQ(nx_motor_track_voltage(&motor, s.sequence, quantized),
              NX_SUCCESS);
    EXPECT_NEAR(motor.integral_q_v, before.integral_q_v - 0.01F, 1e-6F);
    EXPECT_EQ(nx_motor_track_voltage(&motor, s.sequence, quantized),
              NX_ERROR_STATE);
}

TEST(Motor, ActualSampleIntervalIntegratesBothAxesOnceBeforeVectorScaling) {
    nx_motor_t motor{};
    auto c = config();
    c.kp_d = c.kp_q = 6;
    c.ki_q = 200;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    const nx_motor_reference_t r{3, 4, 1200};
    double d = 0;
    double q = 0;
    for (double dt : {50e-6, 75e-6}) {
        nx_motor_voltage_t plan{};
        ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &plan), NX_SUCCESS);
        ASSERT_TRUE(plan.limited);
        d += 300 * dt;
        q += 800 * dt;
        const double vd = 18 + d;
        const double vq = 24 + q;
        const double limit = 24 * 0.9 / std::sqrt(3.0);
        const double scale = limit / std::hypot(vd, vq);
        EXPECT_NEAR(plan.requested_voltage.d, vd, 1e-5);
        EXPECT_NEAR(plan.requested_voltage.q, vq, 1e-5);
        EXPECT_NEAR(plan.planned_voltage.d, vd * scale, 1e-5);
        EXPECT_NEAR(plan.planned_voltage.q, vq * scale, 1e-5);
        ASSERT_EQ(nx_motor_track_voltage(&motor, s.sequence, {7, 9}),
                  NX_SUCCESS);
        d += 1000 * dt * (7 - vd);
        q += 1000 * dt * (9 - vq);
        EXPECT_NEAR(motor.integral_d_v, d, 1e-5);
        EXPECT_NEAR(motor.integral_q_v, q, 1e-5);
        s.sample_time_us = s.angle_time_us = s.observed_at_us = 1075;
        s.apply_time_us = 1125;
        ++s.sequence;
    }
}

TEST(Motor, FinalQuantizedVoltageDeterminesTheOnlyBackCalculationClamp) {
    auto c = config();
    c.kp_q = 12;
    c.integral_limit_v = 0.5F;
    const auto s = sample();
    for (float sign : {-1.0F, 1.0F}) {
        nx_motor_t motor{};
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        const nx_motor_reference_t r{0, sign * 2, 1200};
        nx_motor_voltage_t plan{};
        ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &plan), NX_SUCCESS);
        ASSERT_TRUE(plan.limited);
        EXPECT_NEAR(plan.requested_voltage.q, sign * 24.01, 1e-5);
        /* 122 and 6 high ticks in a 128-tick phase B/C line pair. */
        const double final = sign * 24.0 * (122 - 6) / (128 * std::sqrt(3.0));
        ASSERT_EQ(nx_motor_track_voltage(&motor, s.sequence,
                                         {0, static_cast<float>(final)}),
                  NX_SUCCESS);
        const double integral = sign * 0.01 + 0.05 * (final - sign * 24.01);
        EXPECT_NEAR(motor.integral_q_v, std::clamp(integral, -0.5, 0.5), 1e-5);
        EXPECT_EQ(nx_motor_track_voltage(&motor, s.sequence, {}),
                  NX_ERROR_STATE);
        EXPECT_EQ(motor.last_planned_voltage.q, static_cast<float>(final));
    }
}

TEST(Motor, RepeatedSampleLatchesFaultWithoutChangingOutputOrIntegral) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    const auto s = sample();
    const auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    const auto before = out;
    const float integral = motor.integral_q_v;
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_ERROR_STATE);
    EXPECT_EQ(motor.fault, NX_ERROR_STATE);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
    EXPECT_FLOAT_EQ(motor.integral_q_v, integral);
}

TEST(Motor, DomainEpochAndAngleFreshnessAreCheckedBeforeComputing) {
    for (int which = 0; which < 4; ++which) {
        nx_motor_t motor = {};
        const auto c = config();
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        auto s = sample();
        if (which == 0) {
            ++s.clock_epoch;
        } else if (which == 1) {
            ++s.clock_domain;
        } else if (which == 2) {
            s.angle_time_us -= 21;
        } else {
            s.angle_time_us = s.sample_time_us + 1;
        }
        const auto r = reference();
        nx_motor_output_t out = {};
        EXPECT_NE(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
        EXPECT_NE(motor.fault, NX_SUCCESS);
        EXPECT_FALSE(motor.have_sample);
    }
}

TEST(Motor, ExpiryAtPlannedApplyTimeClosesAdmission) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    const auto s = sample();
    auto r = reference();
    r.valid_until_us = s.apply_time_us;
    nx_motor_output_t out = {};
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_ERROR_TIMEOUT);
    EXPECT_EQ(motor.fault, NX_ERROR_TIMEOUT);
}

TEST(Motor, BadMeasuredCurrentAndBusVoltageNeverPublishOutput) {
    for (int which = 0; which < 5; ++which) {
        nx_motor_t motor = {};
        const auto c = config();
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        auto s = sample();
        if (which == 0) {
            s.phase_current_a[0] = 21;
            s.phase_current_a[1] = -21;
        } else if (which == 1) {
            s.phase_current_a[0] = 1;
        } else if (which == 2) {
            s.bus_voltage_v = 0;
        } else if (which == 3) {
            s.bus_voltage_v = 61;
        } else {
            s.phase_current_a[0] = std::numeric_limits<float>::quiet_NaN();
        }
        const auto r = reference();
        nx_motor_output_t out = {};
        EXPECT_NE(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
        EXPECT_NE(motor.fault, NX_SUCCESS);
        EXPECT_FALSE(motor.have_sample);
    }
}

TEST(Motor, KnownStorageAliasesRejectBeforeMutation) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    const auto before = motor;
    const auto s = sample();
    const auto r = reference();
    auto* out = reinterpret_cast<nx_motor_output_t*>(&motor);
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, out), NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(&motor, &before, sizeof(motor)), 0);
}

TEST(Motor, OutputCommitFailureCanLatchWithoutAutomaticRestart) {
    nx_motor_t motor = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    const auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    ASSERT_EQ(nx_motor_latch_fault(&motor, NX_ERROR_IO), NX_SUCCESS);
    EXPECT_FALSE(motor.track_pending);
    EXPECT_EQ(nx_motor_track_voltage(&motor, s.sequence, {}), NX_ERROR_STATE);
    s.sample_time_us += 50;
    s.angle_time_us += 50;
    s.observed_at_us += 50;
    s.apply_time_us += 50;
    ++s.sequence;
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_ERROR_STATE);
    EXPECT_EQ(motor.fault, NX_ERROR_IO);
    ASSERT_EQ(nx_motor_clear_fault(&motor), NX_SUCCESS);
    EXPECT_FALSE(motor.have_sample);
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
}

TEST(Motor, IndependentInstancesRetainIndependentIntegratorHistory) {
    nx_motor_t first = {};
    nx_motor_t second = {};
    const auto c = config();
    ASSERT_EQ(nx_motor_initialize(&first, &c), NX_SUCCESS);
    ASSERT_EQ(nx_motor_initialize(&second, &c), NX_SUCCESS);
    auto s = sample();
    auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&first, &s, &r, &out), NX_SUCCESS);
    EXPECT_FLOAT_EQ(second.integral_q_v, 0);
    r.iq_a = -2;
    ASSERT_EQ(nx_motor_step(&second, &s, &r, &out), NX_SUCCESS);
    EXPECT_NEAR(first.integral_q_v, -second.integral_q_v, 1e-7F);
}

TEST(MotorCalibration, BoundedOffsetCandidateIsIndependentOfHardwareAndState) {
    nx_motor_offset_t calibration = {};
    ASSERT_EQ(nx_motor_offset_begin(&calibration, 3, 4), NX_SUCCESS);
    const float raw[3][3] = {{100, 200, 300}, {102, 202, 302}, {104, 204, 304}};
    float offsets[] = {7, 8, 9};
    EXPECT_EQ(nx_motor_offset_finish(&calibration, offsets), NX_ERROR_BUSY);
    for (const auto& scan : raw) {
        ASSERT_EQ(nx_motor_offset_add(&calibration, scan), NX_SUCCESS);
    }
    ASSERT_EQ(nx_motor_offset_finish(&calibration, offsets), NX_SUCCESS);
    EXPECT_FLOAT_EQ(offsets[0], 102);
    EXPECT_FLOAT_EQ(offsets[1], 202);
    EXPECT_FLOAT_EQ(offsets[2], 302);
    EXPECT_EQ(nx_motor_offset_add(&calibration, raw[0]), NX_ERROR_STATE);
}

TEST(MotorCalibration, RawCodeMeanIsIndependentOfScanOrdering) {
    nx_motor_offset_t calibration{};
    ASSERT_EQ(nx_motor_offset_begin(&calibration, 65535, 3), NX_SUCCESS);
    for (uint32_t i = 0; i < 65534; ++i) {
        const float raw[] = {i < 32767 ? 2048.0F : 2051.0F,
                             i < 32767 ? 2051.0F : 2048.0F,
                             i % 2 == 0 ? 2048.0F : 2051.0F};
        ASSERT_EQ(nx_motor_offset_add(&calibration, raw), NX_SUCCESS);
    }
    for (float mean : calibration.mean) {
        EXPECT_EQ(mean, 2049.5F);
    }
    const float last[] = {2051, 2051, 2051};
    ASSERT_EQ(nx_motor_offset_add(&calibration, last), NX_SUCCESS);
    float offsets[3]{};
    ASSERT_EQ(nx_motor_offset_finish(&calibration, offsets), NX_SUCCESS);
    const double expected = (32767.0 * 2048 + 32768.0 * 2051) / 65535;
    for (float offset : offsets) {
        EXPECT_EQ(offset, static_cast<float>(expected));
        EXPECT_NEAR(offset, expected, 1.0 / 8192);
    }
}

TEST(MotorCalibration, ExactSpreadIsComparedBeforeRoundingAtTheLimit) {
    for (float initial :
         {std::nextafter(0.5F, 0.0F), 0.5F, std::nextafter(0.5F, 1.0F)}) {
        nx_motor_offset_t calibration{};
        ASSERT_EQ(nx_motor_offset_begin(&calibration, 2, 1), NX_SUCCESS);
        const float first[] = {1, 1, initial};
        const float second[] = {1, 1, 1.5F};
        ASSERT_EQ(nx_motor_offset_add(&calibration, first), NX_SUCCESS);
        const bool excessive = 1.5 - initial > 1;
        EXPECT_EQ(nx_motor_offset_add(&calibration, second),
                  excessive ? NX_ERROR_STATE : NX_SUCCESS);
        EXPECT_EQ(calibration.rejected, excessive);
        EXPECT_EQ(calibration.count, excessive ? 1U : 2U);
    }
}

TEST(MotorCalibration, RejectedNoisySampleCannotBeSilentlySkipped) {
    nx_motor_offset_t calibration = {};
    ASSERT_EQ(nx_motor_offset_begin(&calibration, 3, 1), NX_SUCCESS);
    const float first[] = {100, 200, 300};
    const float noisy[] = {110, 200, 300};
    ASSERT_EQ(nx_motor_offset_add(&calibration, first), NX_SUCCESS);
    EXPECT_EQ(nx_motor_offset_add(&calibration, noisy), NX_ERROR_STATE);
    EXPECT_EQ(nx_motor_offset_add(&calibration, first), NX_ERROR_STATE);
    float offsets[] = {7, 8, 9};
    EXPECT_EQ(nx_motor_offset_finish(&calibration, offsets), NX_ERROR_STATE);
    EXPECT_FLOAT_EQ(offsets[0], 7);
}

TEST(Motor, FullWidthEpochAndSequenceExhaustionPreserveTheirIdentity) {
    nx_motor_t motor = {};
    auto c = config();
    c.clock_epoch = (UINT64_C(1) << 40) + 4;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    auto s = sample();
    s.clock_epoch = c.clock_epoch;
    s.sequence = UINT64_MAX;
    const auto r = reference();
    nx_motor_output_t out = {};
    ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
    s.sample_time_us += 50;
    s.angle_time_us += 50;
    s.observed_at_us += 50;
    s.apply_time_us += 50;
    s.sequence = 0;
    EXPECT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_ERROR_STATE);
    EXPECT_EQ(motor.last_sequence, UINT64_MAX);
    EXPECT_EQ(motor.config.clock_epoch, c.clock_epoch);
}

TEST(Motor, ExcessGapAndOutputPredictionNeverAdvanceControlHistory) {
    for (int which = 0; which < 2; ++which) {
        nx_motor_t motor = {};
        const auto c = config();
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        auto s = sample();
        const auto r = reference();
        nx_motor_output_t out = {};
        ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
        const auto before = out;
        s.sample_time_us += 101;
        s.angle_time_us = s.sample_time_us;
        s.observed_at_us = s.sample_time_us;
        s.apply_time_us = s.sample_time_us + (which == 0 ? 50U : 101U);
        ++s.sequence;
        EXPECT_NE(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
        EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
        EXPECT_EQ(motor.last_sequence, 0);
    }
}

/* Independent SI surface-PMSM plant. Only quantized observations reach the
 * controller; double truth and the delayed actuator remain in this fixture.
 * It is a selected averaged electrical model, not a switching or HIL model. */
struct SurfacePmsm {
    double alpha_a = 0;
    double beta_a = 0;
    double mechanical_rad = 0;
    double mechanical_rad_s = 0;
    float duty[3] = {0.5F, 0.5F, 0.5F};
    double previous_encoder_rad = 0;

    nx_motor_sample_t observe(uint64_t sequence, float bus) {
        auto result = sample();
        result.sequence = sequence;
        result.sample_time_us += sequence * 50;
        result.angle_time_us = result.sample_time_us;
        result.observed_at_us = result.sample_time_us;
        result.apply_time_us = result.sample_time_us + 50;
        result.bus_voltage_v = bus;
        const double phase[3] = {
            alpha_a, -0.5 * alpha_a + std::sqrt(3.0) * 0.5 * beta_a,
            -0.5 * alpha_a - std::sqrt(3.0) * 0.5 * beta_a};
        for (size_t i = 0; i < 3; ++i) {
            result.phase_current_a[i] =
                static_cast<float>(std::round(phase[i] * 1000) / 1000);
        }
        const double encoder = std::round(mechanical_rad * 1e6) / 1e6;
        result.mechanical_angle_rad = static_cast<float>(encoder);
        result.mechanical_velocity_rad_s =
            static_cast<float>((encoder - previous_encoder_rad) / 0.00005);
        previous_encoder_rad = encoder;
        return result;
    }

    void advance(float bus, double load_nm) {
        constexpr double resistance = 2;
        constexpr double inductance = 0.002;
        constexpr double flux = 0.02;
        constexpr double pairs = 2;
        constexpr double inertia = 0.1;
        constexpr double step = 0.000005;
        const double mean =
            (static_cast<double>(duty[0]) + duty[1] + duty[2]) / 3;
        const double va = bus * (duty[0] - mean);
        const double vb = bus * (duty[1] - mean);
        const double vbeta = (va + 2 * vb) / std::sqrt(3.0);
        for (int i = 0; i < 10; ++i) {
            const double angle = pairs * mechanical_rad;
            const double electrical_speed = pairs * mechanical_rad_s;
            const double iq =
                std::cos(angle) * beta_a - std::sin(angle) * alpha_a;
            const double da = (va - resistance * alpha_a +
                               flux * electrical_speed * std::sin(angle)) /
                              inductance;
            const double db = (vbeta - resistance * beta_a -
                               flux * electrical_speed * std::cos(angle)) /
                              inductance;
            const double acceleration =
                (1.5 * pairs * flux * iq - 0.01 * mechanical_rad_s - load_nm) /
                inertia;
            alpha_a += step * da;
            beta_a += step * db;
            mechanical_rad_s += step * acceleration;
            mechanical_rad += step * mechanical_rad_s;
        }
    }
};

TEST(MotorPlant, QuantizedDelayedPmsmTracksCurrentAndReportsBusLimitation) {
    nx_motor_t motor = {};
    auto c = config();
    c.kp_d = 2;
    c.kp_q = 2;
    c.ki_d = 1000;
    c.ki_q = 1000;
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    SurfacePmsm plant;
    auto r = reference();
    r.iq_a = 4;
    constexpr uint64_t steps = 1000000;
    r.valid_until_us = 1000 + (steps + 1) * 50 + 1;
    float first_max_error = 0;
    float low_bus_mean = 0;
    float recovered_error = 0;
    float peak_q = 0;
    float peak_d = 0;
    double peak_integral = 0;
    double peak_current = 0;
    double peak_speed = 0;
    bool limited = false;
    nx_motor_output_t out = {};
    for (uint64_t cycle = 0; cycle < steps; ++cycle) {
        const float bus = cycle >= 1000 && cycle < 2000 ? 12.0F : 24.0F;
        const auto observation = plant.observe(cycle, bus);
        ASSERT_EQ(nx_motor_step(&motor, &observation, &r, &out), NX_SUCCESS)
            << cycle;
        peak_q = std::max(peak_q, out.measured_current.q);
        peak_d = std::max(peak_d, std::abs(out.measured_current.d));
        peak_integral = std::max(
            peak_integral, std::hypot(static_cast<double>(motor.integral_d_v),
                                      motor.integral_q_v));
        peak_current =
            std::max(peak_current, std::hypot(plant.alpha_a, plant.beta_a));
        peak_speed = std::max(peak_speed, std::abs(plant.mechanical_rad_s));
        if (cycle >= 800 && cycle < 1000) {
            first_max_error =
                fmaxf(first_max_error, fabsf(out.measured_current.q - r.iq_a));
        }
        if (cycle >= 1800 && cycle < 2000) {
            low_bus_mean += out.measured_current.q / 200;
            limited = limited || out.limited;
        }
        if (cycle >= 2800) {
            recovered_error = std::max(
                recovered_error, std::abs(out.measured_current.q - r.iq_a));
        }
        /* Delay the new plan by a full frame. Restore supply under a load
         * step, then balance nominal torque for the endurance run. */
        const double load = cycle < 2000 ? 0 : (cycle < 3000 ? 0.04 : 0.24);
        plant.advance(bus, load);
        if (cycle == 2999) {
            EXPECT_GT(plant.mechanical_rad_s, 0);
        }
        for (size_t i = 0; i < 3; ++i) {
            plant.duty[i] = out.duty[i];
        }
    }
    EXPECT_LT(first_max_error, 0.03F);
    EXPECT_TRUE(limited);
    EXPECT_GT(low_bus_mean, 2.5F);
    EXPECT_LT(low_bus_mean, 3.0F);
    EXPECT_LT(recovered_error, 0.03F);
    EXPECT_LT(peak_q - r.iq_a, 0.2F);
    EXPECT_LT(peak_d, 0.05F);
    EXPECT_LT(peak_integral, c.integral_limit_v);
    EXPECT_LT(peak_current, 5);
    EXPECT_LT(peak_speed, 1);
    EXPECT_GT(plant.mechanical_rad_s, 0);
    auto bad = plant.observe(steps, 24);
    bad.valid = false;
    const auto last = out;
    EXPECT_EQ(nx_motor_step(&motor, &bad, &r, &out), NX_ERROR_STATE);
    EXPECT_EQ(std::memcmp(&out, &last, sizeof(out)), 0);
    EXPECT_EQ(motor.fault, NX_ERROR_STATE);
}
} /* namespace */
