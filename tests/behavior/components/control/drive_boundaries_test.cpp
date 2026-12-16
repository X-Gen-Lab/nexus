/**
 * \file            drive_boundaries_test.cpp
 * \brief           Admission, receipt integrity and bidirectional Drive SPSC
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-16
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/drive.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>
#include <thread>

namespace {
constexpr float nan_value = std::numeric_limits<float>::quiet_NaN();
constexpr float largest = std::numeric_limits<float>::max();

/* Compare the same storage before and after rejection, including all slots. */
template <typename T> auto snapshot(const T& value) {
    std::array<unsigned char, sizeof(value)> copy;
    std::memcpy(copy.data(), &value, copy.size());
    return copy;
}

nx_motor_config_t motorConfig() {
    nx_motor_config_t c = {};
    c.pole_pairs = 3;
    c.clock_domain = 5;
    c.clock_epoch = 8;
    c.nominal_period_us = 50;
    c.maximum_gap_us = c.maximum_prediction_us = 100;
    c.kp_q = 1;
    c.ki_q = 20;
    c.current_limit_a = c.phase_current_limit_a = 12;
    c.integral_limit_v = 10;
    c.minimum_bus_voltage_v = 9;
    c.maximum_bus_voltage_v = 36;
    c.maximum_modulation = 1;
    c.anti_windup_per_s = 1000;
    return c;
}

nx_motor_sample_t reading(uint64_t cycle) {
    nx_motor_sample_t s = {};
    s.valid = true;
    s.bus_voltage_v = 24;
    s.clock_domain = 5;
    s.clock_epoch = 8;
    s.sequence = cycle;
    s.sample_time_us = 1000 + 50 * cycle;
    s.angle_time_us = s.sample_time_us;
    s.observed_at_us = s.sample_time_us + 5;
    s.apply_time_us = s.sample_time_us + 50;
    return s;
}

class DriveBoundary : public testing::Test {
  protected:
    nx_drive_references_t refs = {};
    nx_drive_reference_t slots[2] = {};
    nx_drive_reference_t ref = {{0, 1, 5000}, 5, 8, 1, 2, 0, 900};
    nx_drive_t drive = {};
    nx_motor_sample_t sample = reading(1);
    nx_drive_output_t receipt = {};
    nx_drive_feedback_sampler_t sampler = {};
    nx_drive_feedback_queue_t queue = {};
    nx_drive_feedback_t records[2] = {};
    nx_drive_feedback_t record = {
        {5, 8, 1, 1000, 1050, 0, 0, true}, 0, 1, 1, 0, 1};
    void SetUp() override {
        const auto config = motorConfig();
        ASSERT_EQ(nx_drive_references_initialize(&refs, slots, 2, 5, 8),
                  NX_SUCCESS);
        ASSERT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_SUCCESS);
        ASSERT_EQ(nx_drive_feedback_initialize(&queue, records, 2, 5, 8),
                  NX_SUCCESS);
        ASSERT_EQ(nx_drive_feedback_sampler_initialize(&sampler, 5, 8, 1, 50),
                  NX_SUCCESS);
        receipt.reference_generation = 1;
        receipt.voltage.sequence = sample.sequence;
        receipt.adopted_cycle = sample.sequence;
        receipt.adopted_at = sample.observed_at_us;
    }
};

TEST_F(DriveBoundary, RejectedReinitializationPreservesJoinedStorage) {
    const auto old_refs = snapshot(refs);
    const auto old_queue = snapshot(queue);
    const auto old_sampler = snapshot(sampler);
    const auto old_drive = snapshot(drive);
    slots[0] = ref;
    records[1] = record;
    const auto old_slots = snapshot(slots);
    const auto old_records = snapshot(records);
    struct Identity {
        uint32_t count, domain, epoch;
    };
    for (const auto id : {Identity{0, 5, 8}, Identity{1U << 31, 5, 8},
                          Identity{1, 0, 8}, Identity{1, 5, 0}}) {
        SCOPED_TRACE(id.count);
        EXPECT_EQ(nx_drive_references_initialize(&refs, slots, id.count,
                                                 id.domain, id.epoch),
                  NX_ERROR_INVALID);
        EXPECT_EQ(nx_drive_feedback_initialize(&queue, records, id.count,
                                               id.domain, id.epoch),
                  NX_ERROR_INVALID);
    }
    EXPECT_EQ(nx_drive_references_initialize(nullptr, slots, 2, 5, 8),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_references_initialize(&refs, nullptr, 2, 5, 8),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_initialize(nullptr, records, 2, 5, 8),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_initialize(&queue, nullptr, 2, 5, 8),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_drive_feedback_initialize(
            &queue, reinterpret_cast<nx_drive_feedback_t*>(&queue), 1, 5, 8),
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_sampler_initialize(nullptr, 5, 8, 1, 50),
              NX_ERROR_INVALID);
    for (const auto id :
         {Identity{0, 5, 8}, Identity{1, 0, 8}, Identity{1, 5, 0}}) {
        EXPECT_EQ(nx_drive_feedback_sampler_initialize(&sampler, id.domain,
                                                       id.epoch, id.count, 50),
                  NX_ERROR_INVALID);
    }
    EXPECT_EQ(nx_drive_feedback_sampler_initialize(&sampler, 5, 8, 1, 0),
              NX_ERROR_INVALID);
    auto config = motorConfig();
    nx_drive_references_t fresh = {};
    EXPECT_EQ(nx_drive_initialize(nullptr, &config, &refs, 2),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_initialize(&drive, nullptr, &refs, 2), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_initialize(&drive, &config, &fresh, 2),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_initialize(&drive, &config, &refs, 0), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_initialize(&drive, &drive.motor.config, &refs, 2),
              NX_ERROR_INVALID);
    ++config.clock_domain;
    EXPECT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_ERROR_INVALID);
    --config.clock_domain;
    ++config.clock_epoch;
    EXPECT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_ERROR_INVALID);
    --config.clock_epoch;
    config.pole_pairs = 0;
    EXPECT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_ERROR_INVALID);
    EXPECT_EQ(snapshot(drive), old_drive);
    EXPECT_EQ(snapshot(refs), old_refs);
    EXPECT_EQ(snapshot(queue), old_queue);
    EXPECT_EQ(snapshot(slots), old_slots);
    EXPECT_EQ(snapshot(records), old_records);
    EXPECT_EQ(snapshot(sampler), old_sampler);
}

TEST_F(DriveBoundary, OnlyIndependentBuffersMayCrossTheFastBoundary) {
    const auto before = snapshot(drive);
    const auto saved_refs = snapshot(refs);
    const auto saved_slots = snapshot(slots);
    const auto saved_receipt = snapshot(receipt);
    nx_drive_t fresh = {};
    EXPECT_EQ(nx_drive_step(nullptr, &sample, &receipt), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_step(&drive, nullptr, &receipt), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_step(&drive, &sample, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_step(&fresh, &sample, &receipt), NX_ERROR_STATE);
    EXPECT_EQ(nx_drive_track_voltage(nullptr, 1, {}), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_track_voltage(&fresh, 1, {}), NX_ERROR_STATE);
    /* Empty queue: even the legacy implementation will not dereference an
       aliased sample or write a result into the shared storage. */
    for (auto* memory : {static_cast<void*>(&drive), static_cast<void*>(&refs),
                         static_cast<void*>(slots)}) {
        EXPECT_EQ(nx_drive_step(&drive, static_cast<nx_motor_sample_t*>(memory),
                                &receipt),
                  NX_ERROR_INVALID);
        EXPECT_EQ(nx_drive_step(&drive, &sample,
                                static_cast<nx_drive_output_t*>(memory)),
                  NX_ERROR_INVALID);
    }
    EXPECT_EQ(nx_drive_step(&drive, &sample,
                            reinterpret_cast<nx_drive_output_t*>(&sample)),
              NX_ERROR_INVALID);
    EXPECT_EQ(snapshot(drive), before);
    EXPECT_EQ(snapshot(refs), saved_refs);
    EXPECT_EQ(snapshot(slots), saved_slots);
    EXPECT_EQ(snapshot(receipt), saved_receipt);
}

TEST_F(DriveBoundary, BadReferencesDoNotSpendTheGenerationOrAlterFifo) {
    nx_drive_references_t fresh = {};
    slots[1] = ref;
    const auto before = snapshot(refs);
    const auto saved = snapshot(slots);
    EXPECT_EQ(nx_drive_reference_publish(&fresh, &ref), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_reference_publish(&refs, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_reference_publish(&refs, &slots[1]), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_reference_publish(
                  &refs, reinterpret_cast<nx_drive_reference_t*>(&refs)),
              NX_ERROR_INVALID);
    auto reject = [&](nx_drive_reference_t bad) {
        EXPECT_EQ(nx_drive_reference_publish(&refs, &bad), NX_ERROR_INVALID);
        EXPECT_EQ(snapshot(refs), before);
        EXPECT_EQ(snapshot(slots), saved);
    };
    auto bad = ref;
    ++bad.clock_domain;
    reject(bad);
    bad = ref;
    bad.parameters_revision = 0;
    reject(bad);
    bad = ref;
    bad.current.id_a = nan_value;
    reject(bad);
    bad = ref;
    bad.current.iq_a = nan_value;
    reject(bad);
    bad = ref;
    bad.received_at = NX_DEADLINE_NEVER;
    reject(bad);
    bad = ref;
    bad.current.valid_until_us = NX_DEADLINE_NEVER;
    reject(bad);
    bad.current.valid_until_us = bad.received_at;
    reject(bad);
    ref.generation = UINT32_MAX;
    ASSERT_EQ(nx_drive_reference_publish(&refs, &ref), NX_SUCCESS);
    ref.generation = 1;
    EXPECT_EQ(nx_drive_reference_publish(&refs, &ref), NX_ERROR_STATE);
    ASSERT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_SUCCESS);
    EXPECT_EQ(receipt.reference_generation, UINT32_MAX);
    EXPECT_EQ(receipt.command_sequence, 0U);
}

TEST_F(DriveBoundary, FailedCycleCannotReplaceTheLastAdoption) {
    const auto config = motorConfig();
    for (auto bad : {reading(1), reading(2)}) {
        SCOPED_TRACE(bad.sequence);
        ASSERT_EQ(nx_drive_references_initialize(&refs, slots, 2, 5, 8),
                  NX_SUCCESS);
        ASSERT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_SUCCESS);
        ASSERT_EQ(nx_drive_reference_publish(&refs, &ref), NX_SUCCESS);
        ASSERT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_SUCCESS);
        ASSERT_EQ(
            nx_drive_track_voltage(&drive, 1, receipt.voltage.planned_voltage),
            NX_SUCCESS);
        auto pending = ref;
        ++pending.generation;
        ++pending.command_sequence;
        pending.current.iq_a = -2;
        ASSERT_EQ(nx_drive_reference_publish(&refs, &pending), NX_SUCCESS);
        if (bad.sequence == 2) {
            bad.valid = false;
        }
        const auto previous = snapshot(receipt);
        const auto adopted = snapshot(drive.active);
        const auto integral = drive.motor.integral_q_v;
        EXPECT_EQ(nx_drive_step(&drive, &bad, &receipt), NX_ERROR_STATE);
        EXPECT_EQ(refs.consumed, 1U);
        EXPECT_EQ(snapshot(receipt), previous);
        EXPECT_EQ(snapshot(drive.active), adopted);
        EXPECT_EQ(drive.adopted_at, sample.observed_at_us);
        EXPECT_EQ(drive.adopted_cycle, sample.sequence);
        EXPECT_FLOAT_EQ(drive.motor.integral_q_v, integral);
        EXPECT_EQ(drive.fault, NX_ERROR_STATE);
        EXPECT_EQ(drive.motor.fault, NX_ERROR_STATE);
    }
}

TEST_F(DriveBoundary, ForeignSampleCannotAdoptAnyQueuedReference) {
    const auto config = motorConfig();
    for (bool wrong_epoch : {true, false}) {
        ASSERT_EQ(nx_drive_references_initialize(&refs, slots, 2, 5, 8),
                  NX_SUCCESS);
        ASSERT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_SUCCESS);
        ASSERT_EQ(nx_drive_reference_publish(&refs, &ref), NX_SUCCESS);
        auto foreign = sample;
        if (wrong_epoch) {
            ++foreign.clock_epoch;
        } else {
            ++foreign.clock_domain;
        }
        const auto before = snapshot(receipt);
        EXPECT_EQ(nx_drive_step(&drive, &foreign, &receipt), NX_ERROR_STATE);
        EXPECT_FALSE(drive.have_reference);
        EXPECT_EQ(snapshot(receipt), before);
    }
}

TEST_F(DriveBoundary, ExpiredFifoHeadAndReusedAuthorityAreIndependent) {
    nx_drive_reference_t other_slot = {};
    nx_drive_references_t other_refs = {};
    nx_drive_t other = {};
    const auto config = motorConfig();
    ASSERT_EQ(nx_drive_references_initialize(&other_refs, &other_slot, 1, 5, 8),
              NX_SUCCESS);
    ASSERT_EQ(nx_drive_initialize(&other, &config, &other_refs, 2), NX_SUCCESS);
    ref.current.valid_until_us = sample.apply_time_us;
    ASSERT_EQ(nx_drive_reference_publish(&refs, &ref), NX_SUCCESS);
    ++ref.generation;
    ref.current.valid_until_us = reading(2).apply_time_us;
    ASSERT_EQ(nx_drive_reference_publish(&refs, &ref), NX_SUCCESS);
    ASSERT_EQ(nx_drive_reference_publish(&other_refs, &ref), NX_SUCCESS);
    EXPECT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_ERROR_TIMEOUT);
    EXPECT_FALSE(drive.have_reference);
    ASSERT_EQ(nx_drive_step(&other, &sample, &receipt), NX_SUCCESS);
    ASSERT_EQ(
        nx_drive_track_voltage(&other, 1, receipt.voltage.planned_voltage),
        NX_SUCCESS);
    sample = reading(2);
    const auto before = snapshot(receipt);
    EXPECT_EQ(nx_drive_step(&other, &sample, &receipt), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_ERROR_TIMEOUT);
    EXPECT_EQ(snapshot(receipt), before);
    EXPECT_EQ(other.active.generation, 2U);
    EXPECT_EQ(other.adopted_at, reading(1).observed_at_us);
    EXPECT_FALSE(drive.have_reference);
}

TEST_F(DriveBoundary, TrackingOverflowRetainsTheMotorCauseAcrossLaterSteps) {
    auto config = motorConfig();
    config.anti_windup_per_s = 40000;
    ASSERT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_SUCCESS);
    ASSERT_EQ(nx_drive_reference_publish(&refs, &ref), NX_SUCCESS);
    ASSERT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_SUCCESS);
    EXPECT_EQ(nx_drive_track_voltage(&drive, 0, {}), NX_ERROR_STATE);
    EXPECT_EQ(drive.fault, NX_SUCCESS);
    const auto integral = drive.motor.integral_q_v;
    ASSERT_EQ(nx_drive_track_voltage(&drive, 1, {0, largest}),
              NX_ERROR_EXHAUSTED);
    EXPECT_EQ(drive.motor.fault, NX_ERROR_EXHAUSTED);
    EXPECT_EQ(drive.fault, NX_ERROR_EXHAUSTED);
    ASSERT_EQ(nx_drive_inhibit(&refs, NX_ERROR_IO), NX_SUCCESS);
    sample = reading(2);
    const auto before = snapshot(receipt);
    EXPECT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_ERROR_EXHAUSTED);
    EXPECT_EQ(drive.motor.fault, NX_ERROR_EXHAUSTED);
    EXPECT_EQ(drive.fault, NX_ERROR_EXHAUSTED);
    EXPECT_FLOAT_EQ(drive.motor.integral_q_v, integral);
    EXPECT_EQ(snapshot(receipt), before);
}

TEST_F(DriveBoundary, SamplerRejectsOverlappingStorageBeforeUsingInputs) {
    nx_drive_feedback_sampler_t fresh = {};
    const auto before = snapshot(sampler);
    const auto saved = snapshot(record);
    EXPECT_EQ(nx_drive_feedback_sample(nullptr, &sample, 0, &receipt, &record),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_sample(&sampler, nullptr, 0, &receipt, &record),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_sample(&sampler, &sample, 0, nullptr, &record),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_sample(&sampler, &sample, 0, &receipt, nullptr),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_sample(&fresh, &sample, 0, &receipt, &record),
              NX_ERROR_STATE);
    EXPECT_EQ(nx_drive_feedback_sample(
                  &fresh, reinterpret_cast<nx_motor_sample_t*>(&fresh), 0,
                  &receipt, &record),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_sample(
                  &fresh, &sample, 0,
                  reinterpret_cast<nx_drive_output_t*>(&fresh), &record),
              NX_ERROR_INVALID);
    for (auto* memory :
         {static_cast<void*>(&sampler), static_cast<void*>(&sample),
          static_cast<void*>(&receipt)}) {
        EXPECT_EQ(
            nx_drive_feedback_sample(&sampler, &sample, 0, &receipt,
                                     static_cast<nx_drive_feedback_t*>(memory)),
            NX_ERROR_INVALID);
    }
    EXPECT_EQ(snapshot(sampler), before);
    EXPECT_EQ(snapshot(record), saved);
}

TEST_F(DriveBoundary, InvalidObservationsNeverCreateACoverageAnchor) {
    const auto saved = snapshot(record);
    auto reject = [&](auto corrupt) {
        auto s = sample;
        auto r = receipt;
        float position = 0;
        corrupt(s, r, position);
        auto fresh = sampler;
        EXPECT_EQ(nx_drive_feedback_sample(&fresh, &s, position, &r, &record),
                  NX_ERROR_INVALID);
        EXPECT_FALSE(fresh.anchored);
        EXPECT_EQ(
            nx_drive_feedback_sample(&fresh, &sample, 0, &receipt, &record),
            NX_ERROR_INVALID);
        EXPECT_EQ(snapshot(record), saved);
    };
    reject([](auto& s, auto&, float&) { s.valid = false; });
    reject([](auto& s, auto&, float&) { ++s.clock_domain; });
    reject([](auto& s, auto&, float&) { ++s.clock_epoch; });
    reject(
        [](auto& s, auto&, float&) { s.sample_time_us = NX_DEADLINE_NEVER; });
    reject([](auto& s, auto&, float&) {
        s.sample_time_us = s.observed_at_us + 1;
    });
    reject(
        [](auto& s, auto&, float&) { s.observed_at_us = NX_DEADLINE_NEVER; });
    reject([](auto&, auto&, float& p) { p = nan_value; });
    reject([](auto&, auto& r, float&) { r.accepted_iq_a = nan_value; });
    reject([](auto&, auto& r, float&) { r.reference_generation = 0; });
    reject([](auto&, auto& r, float&) { ++r.voltage.sequence; });
    reject([](auto&, auto& r, float&) { ++r.adopted_at; });
}

TEST_F(DriveBoundary, GapWrapAndVelocityOverflowLatchDistinctCauses) {
    const auto before = snapshot(record);
    auto interval = [&](uint64_t first, uint64_t elapsed, float position,
                        nx_result_t error) {
        auto s = sample;
        auto r = receipt;
        auto state = sampler;
        s.sequence = r.adopted_cycle = r.voltage.sequence = first;
        ASSERT_EQ(nx_drive_feedback_sample(&state, &s, 0, &r, &record),
                  NX_ERROR_BUSY);
        s.sequence = r.voltage.sequence = first + 1;
        r.adopted_cycle = s.sequence;
        s.sample_time_us += elapsed;
        s.angle_time_us += elapsed;
        s.observed_at_us += elapsed;
        s.apply_time_us += elapsed;
        EXPECT_EQ(nx_drive_feedback_sample(&state, &s, position, &r, &record),
                  error);
        EXPECT_EQ(nx_drive_feedback_sample(&state, &s, nan_value, &r, &record),
                  error);
        EXPECT_EQ(state.sequence, 0U);
        EXPECT_EQ(snapshot(record), before);
    };
    interval(1, 0, 0, NX_ERROR_STATE);
    interval(UINT64_MAX, 50, 0, NX_ERROR_STATE);
    interval(1, 51, 0, NX_ERROR_TIMEOUT);
    interval(1, 50, largest, NX_ERROR_EXHAUSTED);
}

TEST_F(DriveBoundary, MalformedRecordsCannotDisplaceBootstrapFeedback) {
    nx_drive_feedback_queue_t fresh = {};
    const auto before = snapshot(queue);
    const auto saved = snapshot(records);
    const auto old = snapshot(record);
    EXPECT_EQ(nx_drive_feedback_publish(&fresh, &record), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_take(&fresh, &record), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_feedback_take(&queue, &record), NX_ERROR_EMPTY);
    EXPECT_EQ(snapshot(record), old);
    for (auto* alias :
         {static_cast<nx_drive_feedback_t*>(nullptr),
          reinterpret_cast<nx_drive_feedback_t*>(&queue), &records[1]}) {
        EXPECT_EQ(nx_drive_feedback_publish(&queue, alias), NX_ERROR_INVALID);
        EXPECT_EQ(nx_drive_feedback_take(&queue, alias), NX_ERROR_INVALID);
    }
    auto reject = [&](auto corrupt) {
        auto f = record;
        corrupt(f);
        EXPECT_EQ(nx_drive_feedback_publish(&queue, &f), NX_ERROR_INVALID);
        EXPECT_EQ(snapshot(queue), before);
        EXPECT_EQ(snapshot(records), saved);
    };
    reject([](auto& f) { f.mechanical.valid = false; });
    reject([](auto& f) { ++f.mechanical.clock_domain; });
    reject([](auto& f) { ++f.mechanical.epoch; });
    reject([](auto& f) { f.mechanical.sampled_at = NX_DEADLINE_NEVER; });
    reject(
        [](auto& f) { f.mechanical.interval_start = f.mechanical.sampled_at; });
    reject([](auto& f) { f.fast_first_cycle = f.fast_last_cycle; });
    reject([](auto& f) { f.mechanical.position_rad = nan_value; });
    reject([](auto& f) { f.mechanical.velocity_rad_s = nan_value; });
    reject([](auto& f) { f.accepted_iq_a = nan_value; });
    reject([](auto& f) { f.reference_generation = 0; });
    ASSERT_EQ(nx_drive_feedback_publish(&queue, &record), NX_SUCCESS);
    nx_drive_feedback_t out = {};
    ASSERT_EQ(nx_drive_feedback_take(&queue, &out), NX_SUCCESS);
    EXPECT_EQ(out.command_sequence, 0U);
    EXPECT_EQ(out.reference_generation, 1U);
}

TEST_F(DriveBoundary, InhibitAndCoverageAreIndependentFirstCauses) {
    nx_drive_references_t fresh = {};
    EXPECT_EQ(nx_drive_inhibit(&fresh, NX_ERROR_IO), NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_inhibit(&refs, NX_SUCCESS), NX_ERROR_INVALID);
    ASSERT_EQ(nx_drive_feedback_initialize(&queue, records, 1, 5, 8),
              NX_SUCCESS);
    ASSERT_EQ(nx_drive_feedback_publish(&queue, &record), NX_SUCCESS);
    auto next = record;
    next.fast_first_cycle = next.fast_last_cycle++;
    next.mechanical.interval_start = next.mechanical.sampled_at;
    next.mechanical.sampled_at += 50;
    ++next.mechanical.sequence;
    ASSERT_EQ(nx_drive_inhibit(&refs, NX_ERROR_CANCELLED), NX_SUCCESS);
    EXPECT_EQ(nx_drive_feedback_publish(&queue, &next), NX_ERROR_OVERFLOW);
    EXPECT_EQ(nx_drive_inhibit(&refs, NX_ERROR_IO), NX_SUCCESS);
    EXPECT_EQ(nx_drive_feedback_publish(&queue, &record), NX_ERROR_OVERFLOW);
    EXPECT_EQ(nx_drive_feedback_take(&queue, &record), NX_ERROR_OVERFLOW);
    EXPECT_EQ(nx_drive_reference_publish(&refs, &ref), NX_ERROR_STATE);
    const auto config = motorConfig();
    EXPECT_EQ(nx_drive_initialize(&drive, &config, &refs, 2), NX_ERROR_STATE);
    EXPECT_EQ(nx_drive_step(&drive, &sample, &receipt), NX_ERROR_CANCELLED);
    EXPECT_EQ(nx_drive_track_voltage(&drive, 1, {}), NX_ERROR_STATE);
    for (bool sequence_gap : {false, true}) {
        ASSERT_EQ(nx_drive_feedback_initialize(&queue, records, 2, 5, 8),
                  NX_SUCCESS);
        ASSERT_EQ(nx_drive_feedback_publish(&queue, &record), NX_SUCCESS);
        auto missing = next;
        if (sequence_gap) {
            ++missing.mechanical.sequence;
        } else {
            ++missing.mechanical.interval_start;
        }
        EXPECT_EQ(nx_drive_feedback_publish(&queue, &missing), NX_ERROR_STATE);
        EXPECT_EQ(nx_drive_feedback_publish(&queue, &next), NX_ERROR_STATE);
        EXPECT_EQ(nx_drive_feedback_take(&queue, &record), NX_ERROR_STATE);
    }
}

nx_drive_reference_t numberedReference(uint32_t sequence) {
    const float direct = static_cast<float>(sequence) / 1024;
    return {{direct, -direct, NX_DEADLINE_NEVER - sequence},
            5,
            8,
            sequence,
            2,
            sequence + 7000,
            900 + sequence};
}

TEST_F(DriveBoundary, TwoSlotRoundTripReusesBothRingsAcrossIndexWrap) {
    constexpr uint32_t count = 4096;
    /* Shift the empty rings' index origin before either executor starts.
       Only public calls transfer payloads. Generations never wrap. */
    refs.produced = refs.consumed = UINT32_MAX - 1;
    queue.produced = queue.consumed = UINT32_MAX - 1;
    const auto first = numberedReference(1);
    ASSERT_EQ(nx_drive_reference_publish(&refs, &first), NX_SUCCESS);
    std::atomic<bool> stop{false};
    const auto fast = [&] {
        uint64_t cycle = 0, previous = 0;
        for (uint32_t i = 1; i <= count && !stop.load();) {
            const auto s = reading(++cycle);
            nx_drive_output_t out = {};
            ASSERT_EQ(nx_drive_step(&drive, &s, &out), NX_SUCCESS);
            ASSERT_EQ(nx_drive_track_voltage(&drive, cycle,
                                             out.voltage.planned_voltage),
                      NX_SUCCESS);
            if (out.reference_generation == i - 1) {
                std::this_thread::yield();
                continue;
            }
            const auto expected = numberedReference(i);
            ASSERT_EQ(out.reference_generation, i);
            ASSERT_EQ(out.command_sequence, expected.command_sequence);
            ASSERT_EQ(out.adopted_at, s.observed_at_us);
            ASSERT_EQ(out.adopted_cycle, cycle);
            ASSERT_FLOAT_EQ(out.accepted_id_a, expected.current.id_a);
            ASSERT_FLOAT_EQ(out.accepted_iq_a, expected.current.iq_a);
            ASSERT_EQ(drive.active.received_at, expected.received_at);
            ASSERT_EQ(drive.active.current.valid_until_us,
                      expected.current.valid_until_us);
            /* A stationary shaft. Each observation covers every actual fast
               sample since the preceding adoption, including reused cycles. */
            const nx_drive_feedback_t f = {{5, 8, i,
                                            reading(previous).sample_time_us,
                                            s.sample_time_us, 0, 0, true},
                                           previous,
                                           cycle,
                                           out.reference_generation,
                                           out.command_sequence,
                                           out.accepted_iq_a};
            ASSERT_EQ(nx_drive_feedback_publish(&queue, &f), NX_SUCCESS);
            previous = cycle;
            ++i;
        }
    };
    const auto task = [&] {
        using Clock = std::chrono::steady_clock;
        const auto deadline = Clock::now() + std::chrono::seconds(10);
        uint64_t previous = 0;
        for (uint32_t i = 1; i <= count; ++i) {
            /* At most two requests are in flight. Only the real feedback
               releases credit; no side channel publishes either payload. */
            if (i < count) {
                const auto next = numberedReference(i + 1);
                ASSERT_EQ(nx_drive_reference_publish(&refs, &next), NX_SUCCESS);
            }
            nx_drive_feedback_t item = {};
            auto result = nx_drive_feedback_take(&queue, &item);
            while (result == NX_ERROR_EMPTY && Clock::now() < deadline) {
                std::this_thread::yield();
                result = nx_drive_feedback_take(&queue, &item);
            }
            ASSERT_EQ(result, NX_SUCCESS) << i;
            const auto expected = numberedReference(i);
            ASSERT_EQ(item.mechanical.sequence, i);
            ASSERT_EQ(item.reference_generation, i);
            ASSERT_EQ(item.command_sequence, expected.command_sequence);
            ASSERT_FLOAT_EQ(item.accepted_iq_a, expected.current.iq_a);
            ASSERT_EQ(item.fast_first_cycle, previous);
            ASSERT_GT(item.fast_last_cycle, previous);
            ASSERT_EQ(item.mechanical.interval_start,
                      reading(previous).sample_time_us);
            previous = item.fast_last_cycle;
            ASSERT_EQ(item.mechanical.sampled_at,
                      reading(previous).sample_time_us);
        }
    };
    std::thread worker(fast);
    task();
    stop.store(true);
    worker.join();
    EXPECT_EQ(refs.consumed, count - 2);
    EXPECT_EQ(queue.consumed, count - 2);
}

TEST(DriveBusBoundary, MalformedOrOverflowingDemandsPreserveEveryScale) {
    nx_drive_bus_budget_t budget = {10, 20, 2, 3};
    float demand[] = {1, 2, -3};
    float scales[] = {7, 8, 9};
    const auto saved = snapshot(scales);
    const auto original = snapshot(demand);
    const auto initial = snapshot(budget);
    EXPECT_EQ(nx_drive_bus_limit(nullptr, demand, 3, 10, scales),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_bus_limit(&budget, nullptr, 3, 10, scales),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 3, 10, nullptr),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 0, 10, scales),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, SIZE_MAX, 10, scales),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 2, 10, demand + 1),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 1, 10,
                                 &budget.regeneration_power_w),
              NX_ERROR_INVALID);
    EXPECT_EQ(snapshot(demand), original);
    EXPECT_EQ(snapshot(budget), initial);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 3, 9, scales),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 3, NX_DEADLINE_NEVER, scales),
              NX_ERROR_INVALID);
    const nx_drive_bus_budget_t invalid[] = {
        {10, 10, 1, 1},  {10, NX_DEADLINE_NEVER, 1, 1}, {10, 20, -1, 1},
        {10, 20, 1, -1}, {10, 20, nan_value, 1},        {10, 20, 1, nan_value}};
    for (const auto& b : invalid) {
        EXPECT_EQ(nx_drive_bus_limit(&b, demand, 3, 10, scales),
                  NX_ERROR_INVALID);
    }
    for (float power : {largest, -largest}) {
        demand[1] = demand[2] = power;
        EXPECT_EQ(nx_drive_bus_limit(&budget, demand, 3, 10, scales),
                  NX_ERROR_EXHAUSTED);
        EXPECT_EQ(snapshot(scales), saved);
    }
}

TEST(DriveBusBoundary, UnequalDirectionalLimitsNeverCreditTheOtherAxis) {
    const float demand[] = {2, -16, 6, -16};
    struct Case {
        float consume, regenerate, positive, negative;
    };
    for (const auto c : {Case{2, 24, 0.25F, 0.75F}, Case{0, 32, 0, 1},
                         Case{9, 0, 1, 0}, Case{largest, largest, 1, 1}}) {
        const nx_drive_bus_budget_t b = {10, 20, c.consume, c.regenerate};
        float scales[4] = {};
        ASSERT_EQ(nx_drive_bus_limit(&b, demand, 4, 10, scales), NX_SUCCESS);
        EXPECT_FLOAT_EQ(scales[0], c.positive);
        EXPECT_FLOAT_EQ(scales[2], c.positive);
        EXPECT_FLOAT_EQ(scales[1], c.negative);
        EXPECT_FLOAT_EQ(scales[3], c.negative);
    }
}

} /* namespace */
