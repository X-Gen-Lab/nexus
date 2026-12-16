/**
 * \file            axis_boundaries_test.cpp
 * \brief           Rotary axis boundary and failure atomicity contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-16
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/axis.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>

namespace {
constexpr uint64_t epoch = (UINT64_C(1) << 40) + 7;
constexpr float dt = 0.001F;

template <typename T> auto bytes(const T& value) {
    std::array<unsigned char, sizeof(T)> data{};
    std::memcpy(data.data(), &value, sizeof(value));
    return data;
}

struct Cycle {
    nx_axis_t axis{};
    nx_axis_config_t config{3, epoch, 5000, 1000, NX_AXIS_INHIBIT_AFTER_DWELL};
    nx_axis_parameters_t params{1,    1,   0,  500,    4,     4,    4, 4,
                                1000, -10, 10, 0.001F, 0.01F, 2000, 0};
    nx_axis_feedback_t initial{3, epoch, 1, 1000, 1000, 0, 0, true};
    nx_axis_limits_t limits{-4, 4};
    nx_axis_command_t cmd{NX_AXIS_VELOCITY, 3, epoch, 1, 1000, 100000, 0, 1, 0};
    nx_axis_output_t out{};

    Cycle() {
        out.sample_sequence = 42; /* Detect cleared output on failed steps. */
    }

    nx_result_t start() {
        const auto result = nx_axis_initialize(&axis, &config, &params);
        return result == NX_SUCCESS
                   ? nx_axis_enable(&axis, &initial, initial.sampled_at)
                   : result;
    }

    nx_result_t tick(nx_time_us_t now, float speed = 0, float position = 0) {
        auto sample = axis.feedback;
        sample.sequence++;
        sample.interval_start = sample.sampled_at;
        sample.sampled_at = now;
        sample.position_rad = position;
        sample.velocity_rad_s = speed;
        const auto seconds = static_cast<float>(now - axis.last_step) * 1e-6F;
        return nx_axis_step(&axis, &sample, &limits, now, seconds, &out);
    }
};

TEST(AxisBoundaries, NoAdoptionBeforeAcceptanceEvenAfterReceipt) {
    for (const auto now : {1500U, 1850U, 1900U}) {
        SCOPED_TRACE(now);
        Cycle c;
        ASSERT_EQ(c.start(), NX_SUCCESS);
        c.cmd.received_at = 1800;
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1900), NX_SUCCESS);
        if (now == 1900) {
            ASSERT_EQ(c.tick(now), NX_SUCCESS);
            EXPECT_EQ(c.out.adopted_at, now);
        } else {
            const auto before = bytes(c.out);
            EXPECT_EQ(c.tick(now), NX_ERROR_STATE);
            EXPECT_EQ(c.axis.state, NX_AXIS_FAULT);
            EXPECT_EQ(c.axis.fault, NX_ERROR_STATE);
            EXPECT_EQ(c.axis.output.command_sequence, 0U);
            EXPECT_EQ(bytes(c.out), before);
        }
    }
}

TEST(AxisBoundaries, RestartKeepsReplayFloorWithoutAdoptionReceipt) {
    Cycle c;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
    ASSERT_EQ(c.tick(2000), NX_SUCCESS);
    ASSERT_EQ(nx_axis_disable(&c.axis), NX_SUCCESS);
    const auto sample = c.axis.feedback;
    ASSERT_EQ(nx_axis_enable(&c.axis, &sample, 2000), NX_SUCCESS);
    EXPECT_EQ(nx_axis_accept(&c.axis, &c.cmd, 2000), NX_ERROR_STATE);
    ASSERT_EQ(c.tick(3000), NX_SUCCESS);
    EXPECT_EQ(c.out.state, NX_AXIS_READY);
    EXPECT_EQ(c.out.command_sequence, 0U);
    EXPECT_EQ(c.out.adopted_at, 0U);
    c.cmd.sequence++;
    c.cmd.received_at = 3000;
    c.cmd.valid_until = 4000;
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 3000), NX_SUCCESS);
    ASSERT_EQ(c.tick(4000), NX_SUCCESS);
    EXPECT_TRUE(c.out.command_expired);
    EXPECT_EQ(c.out.command_sequence, 0U);
    EXPECT_EQ(c.out.adopted_at, 0U);
}

TEST(AxisBoundaries, RunningReferenceMustFitNextVelocityEnvelope) {
    for (float sign : {-1.F, 1.F}) {
        SCOPED_TRACE(sign);
        Cycle c;
        c.cmd.velocity_rad_s = sign * 2;
        ASSERT_EQ(c.start(), NX_SUCCESS);
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
        ASSERT_EQ(c.tick(3000), NX_SUCCESS);
        ASSERT_FLOAT_EQ(c.out.reference_velocity_rad_s, sign * 2);
        c.params.revision++;
        c.params.velocity_limit_rad_s = 1;
        c.params.acceleration_rad_s2 = 1;
        const auto before = bytes(c.axis);
        EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_ERROR_STATE);
        EXPECT_EQ(bytes(c.axis), before);
        ASSERT_EQ(c.tick(4000), NX_SUCCESS);
        EXPECT_EQ(c.out.parameters_revision, 1U);
        EXPECT_FLOAT_EQ(c.out.reference_velocity_rad_s, sign * 2);
    }
}

TEST(AxisBoundaries, EquivalentRevisionRetainsAcceptedTracking) {
    Cycle c;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
    ASSERT_EQ(c.tick(2000), NX_SUCCESS);
    ASSERT_FLOAT_EQ(c.out.current_a, 1);
    const auto sample = c.out.sample_sequence;
    ASSERT_EQ(nx_axis_track_current(&c.axis, sample, 0, dt), NX_SUCCESS);
    ASSERT_FLOAT_EQ(c.axis.integral_a, -0.5F);
    c.params.revision++;
    ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
    ASSERT_EQ(c.tick(3000), NX_SUCCESS);
    EXPECT_EQ(c.out.parameters_revision, 2U);
    EXPECT_FLOAT_EQ(c.out.current_a, 0.5F);
    EXPECT_EQ(nx_axis_track_current(&c.axis, sample, 0, dt), NX_ERROR_STATE);
}

TEST(AxisBoundaries, BadFeedbackDuringExpiryKeepsFirstCauseUntilClear) {
    Cycle c;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    c.cmd.valid_until = 3000;
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
    ASSERT_EQ(c.tick(2999), NX_SUCCESS);
    ASSERT_FALSE(c.out.command_expired);
    ASSERT_EQ(c.tick(3000), NX_SUCCESS);
    ASSERT_EQ(c.out.state, NX_AXIS_STOPPING);
    ASSERT_EQ(c.out.fault, NX_ERROR_TIMEOUT);
    c.params.revision++;
    EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_ERROR_STATE);
    const auto before = bytes(c.out);
    EXPECT_EQ(c.tick(4000, std::numeric_limits<float>::infinity()),
              NX_ERROR_STATE);
    EXPECT_EQ(bytes(c.out), before);
    EXPECT_EQ(c.axis.fault, NX_ERROR_TIMEOUT);
    EXPECT_EQ(c.axis.state, NX_AXIS_FAULT);
    EXPECT_EQ(c.tick(5000), NX_ERROR_STATE);
    EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_ERROR_STATE);
    EXPECT_EQ(nx_axis_request_stop(&c.axis), NX_ERROR_STATE);
    EXPECT_EQ(nx_axis_clear_fault(&c.axis), NX_ERROR_STATE);
    const auto sample = c.axis.feedback;
    ASSERT_EQ(nx_axis_disable(&c.axis), NX_SUCCESS);
    EXPECT_EQ(nx_axis_enable(&c.axis, &sample, 5000), NX_ERROR_STATE);
    ASSERT_EQ(nx_axis_clear_fault(&c.axis), NX_SUCCESS);
    EXPECT_EQ(c.axis.state, NX_AXIS_DISABLED);
}

TEST(AxisBoundaries, SignedProfilesAtAndAroundTransitionRespectBothLimits) {
    /* With a=64 and v=4, one 1/64 s tick adds 1 rad/s. Integrate endpoint
     * velocities in binary-exact units. The transition distance is 1/4 rad. */
    struct Profile {
        float distance;
        int ramp;
        int ticks;
    };
    constexpr Profile profiles[]{{0.0625F, 2, 4}, {0.25F, 4, 8}, {0.5F, 4, 12}};
    for (float sign : {-1.F, 1.F}) {
        for (const auto profile : profiles) {
            SCOPED_TRACE(sign * profile.distance);
            Cycle c;
            c.config.maximum_step_us = 15625;
            c.params.acceleration_rad_s2 = 64;
            c.cmd = {NX_AXIS_POSITION,        3, epoch, 1, 1000, 500000,
                     sign * profile.distance, 0, 0};
            ASSERT_EQ(c.start(), NX_SUCCESS);
            ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
            nx_time_us_t now = 1000;
            float position = 0, previous = 0, reference = 0;
            for (int i = 0; i <= profile.ticks; ++i) {
                SCOPED_TRACE(i);
                const int ramp = std::min({i, profile.ramp, profile.ticks - i});
                const float velocity = sign * static_cast<float>(ramp);
                position += (previous + velocity) / 128;
                previous = velocity;
                now += 15625;
                ASSERT_EQ(c.tick(now, -sign, position - sign * 0.5F),
                          NX_SUCCESS);
                EXPECT_FLOAT_EQ(c.out.reference_position_rad, position);
                const float requested = velocity + 2 * sign;
                EXPECT_FLOAT_EQ(c.out.requested_velocity_rad_s, requested);
                reference = std::clamp(std::clamp(requested, -4.F, 4.F),
                                       reference - 1, reference + 1);
                EXPECT_FLOAT_EQ(c.out.reference_velocity_rad_s, reference);
                EXPECT_EQ(c.out.trajectory_complete, i == profile.ticks);
                EXPECT_FALSE(c.out.target_reached);
            }
            EXPECT_FLOAT_EQ(position, c.cmd.position_rad);
            ASSERT_EQ(c.tick(now + 1000, 0, position), NX_SUCCESS);
            EXPECT_FALSE(c.out.target_reached);
            ASSERT_EQ(c.tick(now + 3000, 0, position), NX_SUCCESS);
            EXPECT_TRUE(c.out.target_reached);
            c.params.revision++;
            c.params.velocity_limit_rad_s = 5;
            ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
        }
    }
}

TEST(AxisBoundaries, LastFiniteTicksCannotWrapIdentitiesOrRenewAuthority) {
    Cycle c;
    constexpr auto now = NX_DEADLINE_NEVER - 3000;
    c.initial.interval_start = now;
    c.initial.sampled_at = now;
    c.initial.sequence = UINT32_MAX - 1;
    c.cmd.received_at = now;
    c.cmd.sequence = UINT32_MAX;
    c.cmd.valid_until = now + 2000;
    c.params.revision = UINT32_MAX;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    c.params.revision = 1;
    EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_ERROR_STATE);
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, now), NX_SUCCESS);
    c.cmd.sequence = 1;
    c.cmd.valid_until++;
    EXPECT_EQ(nx_axis_accept(&c.axis, &c.cmd, now), NX_ERROR_STATE);
    ASSERT_EQ(c.tick(now + 1000), NX_SUCCESS);
    EXPECT_EQ(c.out.sample_sequence, UINT32_MAX);
    EXPECT_EQ(c.out.command_sequence, UINT32_MAX);
    EXPECT_EQ(c.out.parameters_revision, UINT32_MAX);
    const auto before = bytes(c.out);
    auto wrapped = c.initial;
    wrapped.sequence = 1;
    wrapped.sampled_at = now + 2000;
    EXPECT_EQ(
        nx_axis_step(&c.axis, &wrapped, &c.limits, now + 2000, dt, &c.out),
        NX_ERROR_STATE);
    EXPECT_EQ(bytes(c.out), before);
    EXPECT_EQ(c.axis.fault, NX_ERROR_STATE);
}

TEST(AxisBoundaries, InvalidRevisionPreservesActiveAndStagedCopies) {
    Cycle c;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    c.params.revision++;
    ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
    const auto before = bytes(c.axis);
    unsigned index = 0;
    auto reject = [&](const nx_axis_parameters_t& p) {
        SCOPED_TRACE(++index);
        EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &p), NX_ERROR_INVALID);
        EXPECT_EQ(bytes(c.axis), before);
    };
    c.params.revision = 0;
    reject(c.params);
    c.params.revision = 3;
    using P = nx_axis_parameters_t;
    for (const auto field :
         {&P::velocity_kp, &P::velocity_ki, &P::tracking_rate_per_s,
          &P::integral_limit_a, &P::position_kp, &P::position_tolerance_rad,
          &P::velocity_tolerance_rad_s}) {
        auto p = c.params;
        p.*field = -1;
        reject(p);
        p.*field = std::numeric_limits<float>::infinity();
        reject(p);
    }
    for (const auto field : {&P::current_limit_a, &P::velocity_limit_rad_s,
                             &P::acceleration_rad_s2}) {
        auto p = c.params;
        p.*field = 0;
        reject(p);
        p.*field = std::numeric_limits<float>::infinity();
        reject(p);
    }
    for (const auto field :
         {&P::minimum_position_rad, &P::maximum_position_rad}) {
        auto p = c.params;
        p.*field *= std::numeric_limits<float>::infinity();
        reject(p);
    }
    c.params.maximum_position_rad = c.params.minimum_position_rad;
    reject(c.params);
    EXPECT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_ERROR_BUSY);
    ASSERT_EQ(c.tick(2000), NX_SUCCESS);
    EXPECT_EQ(c.out.parameters_revision, 2U);
}

TEST(AxisBoundaries, StartupUsesFullObservationIdentityAndExactAge) {
    Cycle c;
    for (const auto config :
         {nx_axis_config_t{3, 0, 1, 1, c.config.stop_policy},
          {3, epoch, 0, 1, c.config.stop_policy},
          {3, epoch, 1, 0, c.config.stop_policy}}) {
        EXPECT_EQ(nx_axis_initialize(&c.axis, &config, &c.params),
                  NX_ERROR_INVALID);
        EXPECT_FALSE(c.axis.initialized);
    }
    ASSERT_EQ(nx_axis_initialize(&c.axis, &c.config, &c.params), NX_SUCCESS);
    c.params.revision++;
    ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
    const auto before = bytes(c.axis);
    const float inf = std::numeric_limits<float>::infinity();
    const nx_axis_feedback_t rejected[]{
        {3, epoch, 0, 1000, 1000, 0, 0, true},
        {4, epoch, 1, 1000, 1000, 0, 0, true},
        {3, 7, 1, 1000, 1000, 0, 0, true},
        {3, epoch, 1, 1001, 1000, 0, 0, true},
        {3, epoch, 1, 1000, 2001, 0, 0, true},
        {3, epoch, 1, 900, 999, 0, 0, true},
        {3, epoch, 1, 1000, 1000, inf, 0, true}};
    for (const auto& f : rejected) {
        SCOPED_TRACE(&f - rejected);
        EXPECT_EQ(nx_axis_enable(&c.axis, &f, 2000), NX_ERROR_STATE);
        EXPECT_EQ(bytes(c.axis), before);
    }
    EXPECT_EQ(nx_axis_enable(&c.axis, &c.initial, NX_DEADLINE_NEVER),
              NX_ERROR_INVALID);
    ASSERT_EQ(nx_axis_enable(&c.axis, &c.initial, 2000), NX_SUCCESS);
    EXPECT_EQ(c.axis.parameters.revision, 2U);
    EXPECT_EQ(nx_axis_enable(&c.axis, &c.initial, 2000), NX_ERROR_STATE);
}

TEST(AxisBoundaries, MissingLifecycleStepsCannotOpenAdmission) {
    Cycle c;
    EXPECT_EQ(nx_axis_disable(&c.axis), NX_ERROR_INVALID);
    EXPECT_EQ(nx_axis_clear_fault(&c.axis), NX_ERROR_STATE);
    EXPECT_EQ(nx_axis_enable(&c.axis, &c.initial, 1000), NX_ERROR_STATE);
    EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_ERROR_STATE);
    for (bool initialized : {false, true}) {
        if (initialized) {
            ASSERT_EQ(nx_axis_initialize(&c.axis, &c.config, &c.params),
                      NX_SUCCESS);
        }
        const auto before = bytes(c.axis);
        EXPECT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_ERROR_STATE);
        EXPECT_EQ(c.tick(2000), NX_ERROR_STATE);
        EXPECT_EQ(nx_axis_track_current(&c.axis, 1, 0, dt), NX_ERROR_STATE);
        EXPECT_EQ(nx_axis_request_stop(&c.axis), NX_ERROR_STATE);
        EXPECT_EQ(bytes(c.axis), before);
    }
}

TEST(AxisBoundaries, AliasesCannotOverwriteTheOnlyOwnedCopy) {
    Cycle c;
    auto& a = c.axis;
    ASSERT_EQ(nx_axis_initialize(&a, &c.config, &c.params), NX_SUCCESS);
    EXPECT_EQ(nx_axis_initialize(&a, &a.config, &c.params), NX_ERROR_INVALID);
    EXPECT_EQ(nx_axis_initialize(&a, &c.config, &a.parameters),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_axis_enable(&a, &a.feedback, 1000), NX_ERROR_INVALID);
    ASSERT_EQ(nx_axis_enable(&a, &c.initial, 1000), NX_SUCCESS);
    ASSERT_EQ(nx_axis_accept(&a, &c.cmd, 1000), NX_SUCCESS);
    const auto before = bytes(a);
    EXPECT_EQ(nx_axis_accept(&a, &a.pending_command, 1000), NX_ERROR_INVALID);
    EXPECT_EQ(nx_axis_stage_parameters(&a, &a.parameters), NX_ERROR_INVALID);
    EXPECT_EQ(nx_axis_step(&a, &a.feedback, &c.limits, 2000, dt, &c.out),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_axis_step(&a, &c.initial, &c.limits, 2000, dt, &a.output),
              NX_ERROR_INVALID);
    EXPECT_EQ(bytes(a), before);
    ASSERT_EQ(c.tick(2000), NX_SUCCESS);
    EXPECT_EQ(c.out.command_sequence, 1U);
}

TEST(AxisBoundaries, RejectedReplacementsLeaveOriginalCandidateIntact) {
    Cycle c;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    c.cmd.received_at = 1100;
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1200), NX_SUCCESS);
    const auto before = bytes(c.axis);
    c.cmd.sequence++;
    c.cmd.received_at = 1200;
    const auto reject = [&](auto field, auto value, nx_result_t error) {
        auto cmd = c.cmd;
        cmd.*field = value;
        EXPECT_EQ(nx_axis_accept(&c.axis, &cmd, 1300), error);
        EXPECT_EQ(bytes(c.axis), before);
    };
    using C = nx_axis_command_t;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    reject(&C::sequence, 0U, NX_ERROR_INVALID);
    reject(&C::valid_until, NX_DEADLINE_NEVER, NX_ERROR_INVALID);
    reject(&C::position_rad, nan, NX_ERROR_INVALID);
    reject(&C::current_a, nan, NX_ERROR_INVALID);
    reject(&C::epoch, 7U, NX_ERROR_STATE);
    reject(&C::clock_domain, 2U, NX_ERROR_STATE);
    reject(&C::received_at, 1099U, NX_ERROR_STATE);
    c.cmd.mode = NX_AXIS_POSITION;
    reject(&C::velocity_rad_s, 1.F, NX_ERROR_INVALID);
    c.cmd.velocity_rad_s = 0;
    reject(&C::position_rad, -11.F, NX_ERROR_INVALID);
    reject(&C::position_rad, 11.F, NX_ERROR_INVALID);
    ASSERT_EQ(c.tick(2000), NX_SUCCESS);
    EXPECT_EQ(c.out.command_sequence, 1U);
    c.cmd.mode = NX_AXIS_VELOCITY;
    EXPECT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1999), NX_ERROR_STATE);
    c.cmd.received_at = 2000;
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 2000), NX_SUCCESS);
    c.cmd.sequence++;
    c.cmd.velocity_rad_s = -1;
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 2100), NX_SUCCESS);
    ASSERT_EQ(c.tick(3000), NX_SUCCESS);
    EXPECT_EQ(c.out.command_sequence, 3U);
    EXPECT_FLOAT_EQ(c.out.requested_velocity_rad_s, -1);
}

TEST(AxisBoundaries, StepRejectionCannotPartiallyCommitPendingRevision) {
    constexpr float inf = std::numeric_limits<float>::infinity();
    const auto reject = [](nx_time_us_t now, float seconds, nx_time_us_t sample,
                           nx_axis_limits_t limits) {
        SCOPED_TRACE(testing::Message()
                     << now << " dt " << seconds << " sample " << sample
                     << " bounds " << limits.minimum_current_a << " "
                     << limits.maximum_current_a);
        Cycle c;
        ASSERT_EQ(c.start(), NX_SUCCESS);
        c.params.revision++;
        ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
        const auto before = bytes(c.out);
        nx_axis_feedback_t f{3, epoch, 2, 1000, sample, 0, 0, true};
        EXPECT_EQ(nx_axis_step(&c.axis, &f, &limits, now, seconds, &c.out),
                  NX_ERROR_STATE);
        EXPECT_EQ(c.axis.state, NX_AXIS_FAULT);
        EXPECT_EQ(c.axis.last_step, 1000U);
        EXPECT_EQ(c.axis.parameters.revision, 1U);
        EXPECT_EQ(bytes(c.out), before);
    };
    reject(NX_DEADLINE_NEVER, dt, 2000, {-4, 4});
    reject(1000, dt, 1000, {-4, 4});
    reject(6001, 0.005001F, 6001, {-4, 4});
    reject(2000, inf, 2000, {-4, 4});
    reject(2000, 0, 2000, {-4, 4});
    reject(2000, dt, 1000, {-4, 4});
    for (const auto range :
         {nx_axis_limits_t{-inf, 4}, {-4, inf}, {1, 4}, {-4, -1}}) {
        reject(2000, dt, 2000, range);
    }
}

TEST(AxisBoundaries, ActivePathProtectsGeometryFeedbackAndDestination) {
    for (float sign : {-1.F, 1.F}) {
        SCOPED_TRACE(sign);
        Cycle c;
        c.cmd = {NX_AXIS_POSITION, 3, epoch, 1, 1000, 100000, sign, 0, 0};
        ASSERT_EQ(c.start(), NX_SUCCESS);
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
        ASSERT_EQ(c.tick(2000, 0, -sign), NX_SUCCESS);
        ASSERT_FALSE(c.out.trajectory_complete);
        c.params.revision++;
        const auto before = bytes(c.axis);
        using P = nx_axis_parameters_t;
        const auto reject = [&](auto field, float value) {
            auto p = c.params;
            p.*field = value;
            EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &p), NX_ERROR_STATE);
            EXPECT_EQ(bytes(c.axis), before);
        };
        reject(&P::minimum_position_rad, -0.5F);
        reject(&P::maximum_position_rad, 0.5F);
        reject(&P::velocity_limit_rad_s, 5);
        reject(&P::acceleration_rad_s2, 500);
        c.params.minimum_position_rad = -1;
        c.params.maximum_position_rad = 1;
        ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
        ASSERT_EQ(c.tick(3000), NX_SUCCESS);
        EXPECT_EQ(c.out.parameters_revision, 2U);
        EXPECT_FLOAT_EQ(c.out.reference_position_rad, sign * 0.0005F);
    }
}

TEST(AxisBoundaries, StopCancelsPendingMoveAndRegulatesUntilHandover) {
    Cycle c;
    c.config.stop_policy = NX_AXIS_HOLD_ZERO_VELOCITY;
    c.initial.velocity_rad_s = 2;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    ASSERT_EQ(nx_axis_request_stop(&c.axis), NX_SUCCESS);
    EXPECT_EQ(c.axis.state, NX_AXIS_READY);
    c.cmd = {NX_AXIS_POSITION, 3, epoch, 1, 1000, 100000, 1, 0, 0};
    EXPECT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_ERROR_BUSY);
    c.cmd.mode = NX_AXIS_CURRENT;
    c.cmd.current_a = -3;
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
    ASSERT_EQ(nx_axis_request_stop(&c.axis), NX_SUCCESS);
    ASSERT_EQ(c.tick(2000), NX_SUCCESS);
    EXPECT_EQ(c.out.command_sequence, 0U);
    EXPECT_FLOAT_EQ(c.out.reference_velocity_rad_s, 1);
    EXPECT_FLOAT_EQ(c.out.current_a, 1);
    ASSERT_EQ(nx_axis_track_current(&c.axis, c.out.sample_sequence, 0, dt),
              NX_SUCCESS);
    ASSERT_EQ(c.tick(3000), NX_SUCCESS);
    EXPECT_EQ(c.out.state, NX_AXIS_STOPPING);
    ASSERT_EQ(c.tick(5000), NX_SUCCESS);
    EXPECT_EQ(c.out.state, NX_AXIS_HOLDING);
    EXPECT_FLOAT_EQ(c.out.current_a, -0.5F);
    EXPECT_EQ(nx_axis_track_current(&c.axis, c.out.sample_sequence, 0, 0.002F),
              NX_SUCCESS);
    c.params.revision++;
    EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_ERROR_STATE);
}

TEST(AxisBoundaries, DirectCurrentReversalRespectsBothClampsWithoutPI) {
    for (float sign : {-1.F, 1.F}) {
        SCOPED_TRACE(sign);
        Cycle c;
        c.limits = {-2, 1};
        c.cmd.mode = NX_AXIS_CURRENT;
        c.cmd.current_a = sign * 6;
        ASSERT_EQ(c.start(), NX_SUCCESS);
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
        ASSERT_EQ(c.tick(2000, -sign), NX_SUCCESS);
        EXPECT_FLOAT_EQ(c.out.requested_current_a, sign * 6);
        EXPECT_FLOAT_EQ(c.out.current_a, sign > 0 ? 1 : -2);
        EXPECT_EQ(nx_axis_track_current(&c.axis, c.out.sample_sequence, 0, dt),
                  NX_SUCCESS);
        c.params.revision++;
        c.params.current_limit_a = 0.5F;
        ASSERT_EQ(nx_axis_stage_parameters(&c.axis, &c.params), NX_SUCCESS);
        ASSERT_EQ(c.tick(3000), NX_SUCCESS);
        EXPECT_FLOAT_EQ(c.out.current_a, sign * 0.5F);
        c.cmd.sequence++;
        c.cmd.current_a *= -1;
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 3000), NX_SUCCESS);
        ASSERT_EQ(c.tick(4000), NX_SUCCESS);
        EXPECT_FLOAT_EQ(c.out.current_a, -sign * 0.5F);
        EXPECT_FLOAT_EQ(c.axis.integral_a, 0);
    }
}

TEST(AxisBoundaries, FiniteInputsCanOverflowBeforeCommit) {
    constexpr auto large = std::numeric_limits<float>::max();
    using P = nx_axis_parameters_t;
    for (auto field : {&P::velocity_kp, &P::velocity_ki, &P::position_kp}) {
        Cycle c;
        c.params.*field = large;
        c.cmd.velocity_rad_s = 2;
        if (field == &P::position_kp) {
            c.cmd.mode = NX_AXIS_POSITION;
            c.cmd.velocity_rad_s = 0;
        }
        ASSERT_EQ(c.start(), NX_SUCCESS);
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
        const auto before = bytes(c.out);
        EXPECT_EQ(c.tick(3000, 0, -2), NX_ERROR_EXHAUSTED);
        EXPECT_EQ(c.axis.state, NX_AXIS_FAULT);
        EXPECT_EQ(c.axis.fault, NX_ERROR_EXHAUSTED);
        EXPECT_EQ(c.axis.output.command_sequence, 0U);
        EXPECT_EQ(c.axis.last_step, 1000U);
        EXPECT_EQ(bytes(c.out), before);
    }
}

TEST(AxisBoundaries, SignedSaturationFreezesThenReleasesAcrossZero) {
    for (float sign : {-1.F, 1.F}) {
        SCOPED_TRACE(sign);
        Cycle c;
        c.params.velocity_ki = 100;
        c.limits = {-0.5F, 0.5F};
        c.cmd.velocity_rad_s = sign * 8;
        ASSERT_EQ(c.start(), NX_SUCCESS);
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
        ASSERT_EQ(c.tick(5000), NX_SUCCESS);
        EXPECT_FLOAT_EQ(c.out.reference_velocity_rad_s, 4 * sign);
        EXPECT_FLOAT_EQ(c.out.current_a, 0.5F * sign);
        EXPECT_FLOAT_EQ(c.axis.integral_a, 0);
        c.cmd.sequence++;
        c.cmd.received_at = 5000;
        c.cmd.velocity_rad_s = -sign;
        ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 5000), NX_SUCCESS);
        ASSERT_EQ(c.tick(9000), NX_SUCCESS);
        EXPECT_FLOAT_EQ(c.out.reference_velocity_rad_s, 0);
        c.limits = {-2, 2};
        ASSERT_EQ(c.tick(10000), NX_SUCCESS);
        EXPECT_FLOAT_EQ(c.out.reference_velocity_rad_s, -sign);
        EXPECT_FLOAT_EQ(c.out.current_a, -1.1F * sign);
    }
}

TEST(AxisBoundaries, FailedRetuningAndTrackingKeepLastCycleAvailable) {
    Cycle c;
    c.cmd.velocity_rad_s = 2;
    ASSERT_EQ(c.start(), NX_SUCCESS);
    ASSERT_EQ(nx_axis_accept(&c.axis, &c.cmd, 1000), NX_SUCCESS);
    ASSERT_EQ(c.tick(3000), NX_SUCCESS);
    const auto before = bytes(c.axis);
    c.params.revision++;
    using P = nx_axis_parameters_t;
    const auto reject = [&](auto field, float value) {
        auto p = c.params;
        p.*field = value;
        EXPECT_EQ(nx_axis_stage_parameters(&c.axis, &p), NX_ERROR_INVALID);
    };
    reject(&P::velocity_kp, std::numeric_limits<float>::max());
    reject(&P::velocity_kp, 4);
    reject(&P::current_limit_a, 1);
    const auto track = [&](float current, float seconds) {
        return nx_axis_track_current(&c.axis, c.out.sample_sequence, current,
                                     seconds);
    };
    const float inf = std::numeric_limits<float>::infinity();
    EXPECT_EQ(track(inf, 2 * dt), NX_ERROR_INVALID);
    EXPECT_EQ(track(0, inf), NX_ERROR_INVALID);
    EXPECT_EQ(track(0, 0), NX_ERROR_INVALID);
    EXPECT_EQ(track(5, 2 * dt), NX_ERROR_STATE);
    EXPECT_EQ(bytes(c.axis), before);
    ASSERT_EQ(track(0, 2 * dt), NX_SUCCESS);
    EXPECT_FLOAT_EQ(c.axis.integral_a, -2);
}

} /* namespace */
