/**
 * \file            motor_boundaries_test.cpp
 * \brief           Motor input boundaries and transactional failure contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-16
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/motor.h"
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>

namespace {
constexpr float largest = std::numeric_limits<float>::max();
constexpr float infinity = std::numeric_limits<float>::infinity();
constexpr float invalid = std::numeric_limits<float>::quiet_NaN();

template <typename T> auto bytes(const T& object) {
    std::array<unsigned char, sizeof(T)> copy;
    std::memcpy(copy.data(), &object, copy.size());
    return copy;
}

auto latched(const nx_motor_t& motor, nx_result_t error) {
    nx_motor_t expected;
    std::memcpy(&expected, &motor, sizeof(motor));
    expected.fault = error;
    expected.track_pending = false;
    return bytes(expected);
}

nx_motor_config_t profile() {
    nx_motor_config_t c = {};
    c.pole_pairs = 2;
    c.clock_domain = 1;
    c.clock_epoch = 8;
    c.nominal_period_us = 50;
    c.maximum_gap_us = 100;
    c.maximum_angle_age_us = 20;
    c.maximum_prediction_us = 80;
    c.kp_d = c.kp_q = 1;
    c.ki_d = c.ki_q = 100;
    c.current_limit_a = 5;
    c.phase_current_limit_a = 10;
    c.current_sum_tolerance_a = 0.25F;
    c.integral_limit_v = 10;
    c.minimum_bus_voltage_v = 6;
    c.maximum_bus_voltage_v = 48;
    c.maximum_modulation = 1;
    c.anti_windup_per_s = 1000;
    return c;
}

nx_motor_sample_t frame(uint64_t time_us, uint64_t sequence) {
    nx_motor_sample_t s = {};
    s.bus_voltage_v = 24;
    s.sample_time_us = s.angle_time_us = s.observed_at_us = time_us;
    s.apply_time_us = time_us + 50;
    s.sequence = sequence;
    s.clock_domain = 1;
    s.clock_epoch = 8;
    s.valid = true;
    return s;
}

TEST(MotorBoundaries, EveryInvalidProfileFieldPreservesUnusedStorage) {
    using Config = nx_motor_config_t;
    nx_motor_t motor = {};
    const auto unused = bytes(motor);
    const auto reject = [&](auto field, auto value) {
        auto c = profile();
        c.*field = value;
        EXPECT_EQ(nx_motor_initialize(&motor, &c), NX_ERROR_INVALID);
        EXPECT_EQ(bytes(motor), unused);
    };
    for (auto field : {&Config::clock_domain, &Config::pole_pairs,
                       &Config::nominal_period_us}) {
        reject(field, 0U);
    }
    reject(&Config::clock_epoch, UINT64_C(0));
    reject(&Config::pole_pairs, 65536U);
    reject(&Config::electrical_offset_rad, invalid);
    for (auto field :
         {&Config::kp_d, &Config::kp_q, &Config::ki_d, &Config::ki_q,
          &Config::anti_windup_per_s, &Config::current_sum_tolerance_a,
          &Config::minimum_duty}) {
        reject(field, infinity);
        reject(field, -1.0F);
    }
    for (auto field :
         {&Config::current_limit_a, &Config::phase_current_limit_a,
          &Config::integral_limit_v, &Config::minimum_bus_voltage_v,
          &Config::maximum_modulation}) {
        reject(field, invalid);
        reject(field, 0.0F);
    }
    reject(&Config::maximum_bus_voltage_v, infinity);
    reject(&Config::maximum_bus_voltage_v, profile().minimum_bus_voltage_v);
    reject(&Config::maximum_modulation, std::nextafter(1.0F, infinity));
    auto c = profile();
    c.pole_pairs = 65535;
    c.maximum_gap_us = c.nominal_period_us;
    c.minimum_duty = std::nextafter(0.5F, 0.0F);
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    const auto live = bytes(motor);
    EXPECT_EQ(nx_motor_initialize(&motor, &motor.config), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_initialize(&motor, &c), NX_ERROR_STATE);
    EXPECT_EQ(bytes(motor), live);
}

TEST(MotorBoundaries, TransformsPublishNeitherPartialNorOverflowingVectors) {
    nx_motor_ab_t ab = {7, -3};
    nx_motor_dq_t dq = {-2, 9};
    const auto before_ab = bytes(ab);
    const auto before_dq = bytes(dq);
    const float zero[3] = {};
    EXPECT_EQ(nx_motor_clarke(nullptr, &ab), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_clarke(zero, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_park(ab, 0, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_inverse_park(dq, 0, nullptr), NX_ERROR_INVALID);
    const float nonfinite[][3] = {
        {invalid, 1, 2}, {1, -infinity, 2}, {1, 2, infinity}};
    for (const auto& v : nonfinite) {
        EXPECT_EQ(nx_motor_clarke(v, &ab), NX_ERROR_INVALID);
        EXPECT_EQ(nx_motor_inverse_park({v[0], v[1]}, v[2], &ab),
                  NX_ERROR_INVALID);
        EXPECT_EQ(bytes(ab), before_ab);
    }
    EXPECT_EQ(nx_motor_park({1, invalid}, 0, &dq), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_park({1, 2}, -infinity, &dq), NX_ERROR_INVALID);
    const float extremes[][3] = {{largest, -largest, -largest},
                                 {0, largest, -largest}};
    for (const auto& v : extremes) {
        EXPECT_EQ(nx_motor_clarke(v, &ab), NX_ERROR_EXHAUSTED);
        EXPECT_EQ(bytes(ab), before_ab);
    }
    for (float angle : {0.78539816F, -0.78539816F}) {
        EXPECT_EQ(nx_motor_park({largest, largest}, angle, &dq),
                  NX_ERROR_EXHAUSTED);
        EXPECT_EQ(nx_motor_inverse_park({largest, largest}, angle, &ab),
                  NX_ERROR_EXHAUSTED);
        EXPECT_EQ(bytes(ab), before_ab);
        EXPECT_EQ(bytes(dq), before_dq);
    }
}

/* Establish a real previous plan, including a pending tracking opportunity.
 * A rejected cycle may only latch its error and close tracking. */
void expect_failure(nx_result_t error, const nx_motor_sample_t& s,
                    nx_motor_reference_t r = {3, 4, 3000000},
                    const nx_motor_config_t& c = profile()) {
    const auto first = frame(1000, 8);
    const nx_motor_reference_t previous = {0.25F, -0.5F, 1100};
    const auto check = [&](const char* mode, auto step, auto out) {
        SCOPED_TRACE(::testing::Message()
                     << mode << " seq " << s.sequence << " time "
                     << s.sample_time_us << " dq " << r.id_a << ", " << r.iq_a);
        nx_motor_t motor = {};
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        ASSERT_EQ(step(&motor, &first, &previous, &out), NX_SUCCESS);
        const auto published = bytes(out);
        const auto expected = latched(motor, error);
        ASSERT_EQ(step(&motor, &s, &r, &out), error);
        EXPECT_EQ(bytes(out), published);
        EXPECT_EQ(bytes(motor), expected);
    };
    check("duty", nx_motor_step, nx_motor_output_t{});
    check("voltage", nx_motor_voltage_step, nx_motor_voltage_t{});
}

TEST(MotorBoundaries, AdmissionChecksCurrentMagnitudeAndEverySensor) {
    const auto s = frame(1050, 9);
    for (auto field : {&nx_motor_sample_t::mechanical_angle_rad,
                       &nx_motor_sample_t::mechanical_velocity_rad_s,
                       &nx_motor_sample_t::bus_voltage_v}) {
        auto bad = s;
        bad.*field = -infinity;
        expect_failure(NX_ERROR_INVALID, bad);
    }
    expect_failure(NX_ERROR_INVALID, s, {invalid, 1, 1200});
    expect_failure(NX_ERROR_INVALID, s, {1, infinity, 1200});
    /* Both neighbours exceed 5 A. Rounding the norm to float can hide the
     * first excess even though the input components are distinct. */
    expect_failure(NX_ERROR_INVALID, s,
                   {std::nextafter(3.0F, infinity), 4, 1200});
    expect_failure(NX_ERROR_INVALID, s,
                   {3, std::nextafter(4.0F, infinity), 1200});
    auto c = profile();
    c.phase_current_limit_a = largest;
    auto overflow = s;
    overflow.phase_current_a[0] = overflow.phase_current_a[1] = largest;
    expect_failure(NX_ERROR_INVALID, overflow, {0, 0, 1200}, c);
    /* A balanced scan can still overflow the stationary beta component. */
    overflow.phase_current_a[0] = 0;
    overflow.phase_current_a[2] = -largest;
    expect_failure(NX_ERROR_EXHAUSTED, overflow, {0, 0, 1200}, c);
}

TEST(MotorBoundaries, InclusiveLimitsAllowTheLastMicrosecondBeforeExpiry) {
    const auto c = profile();
    for (float bus : {c.minimum_bus_voltage_v, c.maximum_bus_voltage_v}) {
        nx_motor_t motor = {};
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        nx_motor_output_t out = {};
        for (auto s : {frame(1000, 8), frame(1100, 9)}) {
            s.angle_time_us -= 20;
            s.apply_time_us += 10;
            s.bus_voltage_v = bus;
            s.phase_current_a[0] = 10;
            s.phase_current_a[1] = -10;
            s.phase_current_a[2] = 0.25F;
            const nx_motor_reference_t r = {3, 4, s.apply_time_us + 1};
            ASSERT_EQ(nx_motor_step(&motor, &s, &r, &out), NX_SUCCESS);
            EXPECT_EQ(out.sequence, s.sequence);
        }
    }
}

TEST(MotorBoundaries, ANewObservationCannotHideOldSamplesOrLostFrames) {
    for (uint64_t t : {999U, 1000U}) {
        auto s = frame(t, 9);
        s.observed_at_us = 1050;
        s.apply_time_us = 1060;
        expect_failure(NX_ERROR_STATE, s);
    }
    expect_failure(NX_ERROR_STATE, frame(1050, 10));
    auto s = frame(1050, 9);
    expect_failure(NX_ERROR_TIMEOUT, s, {0, 0, s.apply_time_us - 1});
    expect_failure(NX_ERROR_TIMEOUT, s, {0, 0, UINT64_MAX});
    s.apply_time_us = UINT64_MAX;
    expect_failure(NX_ERROR_STATE, s);
    s.sample_time_us = s.angle_time_us = s.observed_at_us = UINT64_MAX;
    expect_failure(NX_ERROR_STATE, s);
}

TEST(MotorBoundaries, FiniteInputCanOverflowPredictionOrEitherPiAxis) {
    auto s = frame(1050, 9);
    s.mechanical_velocity_rad_s = largest;
    expect_failure(NX_ERROR_EXHAUSTED, s);
    auto delayed = profile();
    delayed.maximum_prediction_us = 2000000;
    s.apply_time_us = s.angle_time_us + delayed.maximum_prediction_us;
    s.mechanical_velocity_rad_s = largest / 2;
    expect_failure(NX_ERROR_EXHAUSTED, s, {0, 0, 3000000}, delayed);
    for (auto field : {&nx_motor_config_t::kp_d, &nx_motor_config_t::kp_q,
                       &nx_motor_config_t::ki_d, &nx_motor_config_t::ki_q,
                       &nx_motor_config_t::anti_windup_per_s}) {
        auto c = profile();
        c.maximum_gap_us = 1000000;
        c.*field = largest;
        expect_failure(NX_ERROR_EXHAUSTED, frame(1001000, 9), {3, 4, 2000000},
                       c);
    }
}

TEST(MotorBoundaries, OverflowingNormCannotWriteTheCallersErrno) {
    const auto s = frame(1000, 8);
    for (bool target : {true, false}) {
        SCOPED_TRACE(target);
        auto c = profile();
        c.current_limit_a = largest;
        c.kp_d = c.kp_q = target ? 1 : largest;
        nx_motor_t motor = {};
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        const float axis = target ? largest : 1;
        const nx_motor_reference_t r = {axis, axis, 1200};
        nx_motor_voltage_t out = {};
        const int saved = errno;
        errno = EDOM;
        const auto result = nx_motor_voltage_step(&motor, &s, &r, &out);
        const int after = errno;
        errno = saved;
        EXPECT_EQ(result, target ? NX_ERROR_INVALID : NX_ERROR_EXHAUSTED);
        EXPECT_EQ(after, EDOM);
        EXPECT_EQ(motor.fault, result);
        EXPECT_FALSE(motor.have_sample);
    }
}

TEST(MotorBoundaries, MissingOrOverlappingStorageNeverStartsATransaction) {
    nx_motor_t motor = {};
    auto s = frame(1000, 8);
    const nx_motor_reference_t r = {3, 4, 1200};
    nx_motor_voltage_t out = {};
    const auto c = profile();
    EXPECT_EQ(nx_motor_initialize(nullptr, &c), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_initialize(&motor, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_voltage_step(&motor, &s, &r, &out), NX_ERROR_STATE);
    ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
    const auto live = bytes(motor);
    const auto sample = bytes(s);
    const auto empty = bytes(out);
    const auto step = nx_motor_voltage_step;
    EXPECT_EQ(step(nullptr, &s, &r, &out), NX_ERROR_INVALID);
    EXPECT_EQ(step(&motor, nullptr, &r, &out), NX_ERROR_INVALID);
    EXPECT_EQ(step(&motor, &s, nullptr, &out), NX_ERROR_INVALID);
    EXPECT_EQ(step(&motor, &s, &r, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(
        step(&motor, reinterpret_cast<nx_motor_sample_t*>(&motor), &r, &out),
        NX_ERROR_INVALID);
    EXPECT_EQ(
        step(&motor, &s, reinterpret_cast<nx_motor_reference_t*>(&motor), &out),
        NX_ERROR_INVALID);
    EXPECT_EQ(step(&motor, &s, &r, reinterpret_cast<nx_motor_voltage_t*>(&s)),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        step(&motor, &s, reinterpret_cast<nx_motor_reference_t*>(&out), &out),
        NX_ERROR_INVALID);
    auto* phases = s.phase_current_a;
    EXPECT_EQ(
        nx_motor_clarke(phases, reinterpret_cast<nx_motor_ab_t*>(phases + 1)),
        NX_ERROR_INVALID);
    EXPECT_EQ(bytes(motor), live);
    EXPECT_EQ(bytes(s), sample);
    EXPECT_EQ(bytes(out), empty);
}

TEST(MotorBoundaries, TrackingOverflowClosesAdmissionAndRetainsFirstFault) {
    auto c = profile();
    c.anti_windup_per_s = 100000;
    const auto s = frame(1000, 8);
    const nx_motor_reference_t r = {3, 4, 1200};
    for (const auto& final_plan :
         {nx_motor_dq_t{largest, 0}, nx_motor_dq_t{0, -largest}}) {
        nx_motor_t motor = {};
        nx_motor_voltage_t out = {};
        ASSERT_EQ(nx_motor_initialize(&motor, &c), NX_SUCCESS);
        ASSERT_EQ(nx_motor_voltage_step(&motor, &s, &r, &out), NX_SUCCESS);
        const auto ready = bytes(motor);
        EXPECT_EQ(nx_motor_track_voltage(&motor, 8, {0, invalid}),
                  NX_ERROR_INVALID);
        EXPECT_EQ(nx_motor_latch_fault(&motor, NX_SUCCESS), NX_ERROR_INVALID);
        EXPECT_EQ(bytes(motor), ready);
        const auto expected = latched(motor, NX_ERROR_EXHAUSTED);
        EXPECT_EQ(nx_motor_track_voltage(&motor, 8, final_plan),
                  NX_ERROR_EXHAUSTED);
        EXPECT_EQ(nx_motor_latch_fault(&motor, NX_ERROR_IO), NX_SUCCESS);
        EXPECT_EQ(nx_motor_track_voltage(&motor, 8, out.planned_voltage),
                  NX_ERROR_STATE);
        EXPECT_EQ(bytes(motor), expected);
        ASSERT_EQ(nx_motor_clear_fault(&motor), NX_SUCCESS);
        EXPECT_EQ(motor.integral_d_v, 0);
        EXPECT_EQ(motor.integral_q_v, 0);
        EXPECT_EQ(nx_motor_track_voltage(&motor, 8, out.planned_voltage),
                  NX_ERROR_STATE);
    }
}

TEST(MotorBoundaries, NoFaultOrTrackingOperationsOnUnusedStorage) {
    nx_motor_t motor = {};
    const auto unused = bytes(motor);
    EXPECT_EQ(nx_motor_latch_fault(nullptr, NX_ERROR_IO), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_latch_fault(&motor, NX_ERROR_IO), NX_ERROR_STATE);
    EXPECT_EQ(nx_motor_clear_fault(nullptr), NX_ERROR_STATE);
    EXPECT_EQ(nx_motor_clear_fault(&motor), NX_ERROR_STATE);
    EXPECT_EQ(nx_motor_track_voltage(nullptr, 8, {}), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_track_voltage(&motor, 8, {}), NX_ERROR_STATE);
    EXPECT_EQ(bytes(motor), unused);
}

TEST(MotorBoundaries, OffsetCandidatesRequireAValidCountSpanAndOwnStorage) {
    nx_motor_offset_t candidate = {};
    const auto unused = bytes(candidate);
    float scan[] = {1, 2, 3};
    EXPECT_EQ(nx_motor_offset_add(&candidate, scan), NX_ERROR_STATE);
    EXPECT_EQ(nx_motor_offset_finish(&candidate, scan), NX_ERROR_STATE);
    EXPECT_EQ(nx_motor_offset_begin(nullptr, 1, 0), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_begin(&candidate, 0, 0), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_begin(&candidate, 65536, 0), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_begin(&candidate, 1, -1), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_begin(&candidate, 1, invalid), NX_ERROR_INVALID);
    EXPECT_EQ(bytes(candidate), unused);
    ASSERT_EQ(nx_motor_offset_begin(&candidate, 65535, 0), NX_SUCCESS);
    const auto active = bytes(candidate);
    EXPECT_EQ(nx_motor_offset_add(nullptr, scan), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_add(&candidate, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_finish(nullptr, scan), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_finish(&candidate, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_add(&candidate, candidate.mean),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_motor_offset_finish(&candidate, candidate.maximum),
              NX_ERROR_INVALID);
    EXPECT_EQ(bytes(candidate), active);
    for (unsigned i = 0; i < 65535; ++i) {
        ASSERT_EQ(nx_motor_offset_add(&candidate, scan), NX_SUCCESS);
    }
    float result[3] = {};
    ASSERT_EQ(nx_motor_offset_finish(&candidate, result), NX_SUCCESS);
    EXPECT_EQ(bytes(result), bytes(scan));
}

TEST(MotorBoundaries, BadThirdPhasePoisonsTheScanWithoutUpdatingOtherPhases) {
    const float first[] = {1, 2, -largest};
    for (float last : {invalid, infinity, largest}) {
        SCOPED_TRACE(last);
        nx_motor_offset_t candidate = {};
        ASSERT_EQ(nx_motor_offset_begin(&candidate, 2, largest), NX_SUCCESS);
        ASSERT_EQ(nx_motor_offset_add(&candidate, first), NX_SUCCESS);
        const float bad[] = {3, 4, last};
        nx_motor_offset_t expected;
        std::memcpy(&expected, &candidate, sizeof(candidate));
        expected.rejected = true;
        EXPECT_EQ(nx_motor_offset_add(&candidate, bad),
                  last == largest ? NX_ERROR_STATE : NX_ERROR_INVALID);
        EXPECT_EQ(nx_motor_offset_add(&candidate, first), NX_ERROR_STATE);
        EXPECT_EQ(bytes(candidate), bytes(expected));
        float out[] = {9, 8, 7};
        const auto prior = bytes(out);
        EXPECT_EQ(nx_motor_offset_finish(&candidate, out), NX_ERROR_STATE);
        EXPECT_EQ(bytes(out), prior);
    }
}
} /* namespace */
