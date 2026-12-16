/**
 * \file            modulation_control_test.cpp
 * \brief           Real carrier-window and quantized-voltage planning contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-24
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/modulation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>

namespace {
nx_modulation_config_t profile() {
    nx_modulation_config_t c = {};
    c.topology = NX_MODULATION_THREE_SHUNT;
    c.alignment = NX_MODULATION_CENTER_ALIGNED;
    c.period_ticks = 1000;
    c.minimum_duty_ticks = 50;
    c.maximum_duty_ticks = 950;
    c.deadtime_ticks = 2;
    c.settling_ticks = 3;
    c.aperture_ticks = 4;
    c.conversion_ticks = 8;
    c.irq_ticks = 2;
    c.compute_ticks = 10;
    c.rearm_ticks = 2;
    c.commit_before_ticks = 980;
    c.sensor_mask = 7;
    c.samples_per_trigger = 2;
    return c;
}
unsigned vector_at(const nx_modulation_output_t& plan, uint32_t period,
                   uint32_t tick) {
    unsigned vector = 0;
    for (unsigned i = 0; i != 3; ++i) {
        const auto relative =
            (static_cast<uint64_t>(tick) + period - plan.start_ticks[i]) %
            period;
        if (relative < plan.duty_ticks[i])
            vector |= 1U << (2U - i);
    }
    return vector;
}
TEST(ModulationControl, CenteredZeroVoltageHasOneValidLowSideObservation) {
    const auto c = profile();
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {0, 0}, 24, &out), NX_SUCCESS);
    for (unsigned i = 0; i != 3; ++i) {
        EXPECT_EQ(out.duty_ticks[i], 500U);
        EXPECT_EQ(out.start_ticks[i], 750U);
    }
    EXPECT_EQ(out.sample_count, 1);
    EXPECT_EQ(out.samples[0].switching_vector, 0);
    EXPECT_EQ(out.samples[0].phase_mask, 3);
    EXPECT_FLOAT_EQ(out.voltage.alpha, 0);
    EXPECT_FLOAT_EQ(out.voltage.beta, 0);
    EXPECT_FALSE(out.phase_shifted);
}
TEST(ModulationControl, FinalVoltageComesFromQuantizedPulseWidths) {
    const auto c = profile();
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {8.123F, 4.567F}, 24, &out), NX_SUCCESS);
    const float a = 24 * static_cast<float>(out.duty_ticks[0]) / 1000;
    const float b = 24 * static_cast<float>(out.duty_ticks[1]) / 1000;
    const float d = 24 * static_cast<float>(out.duty_ticks[2]) / 1000;
    EXPECT_NEAR(out.voltage.alpha, (2 * a - b - d) / 3, 1e-5F);
    EXPECT_NEAR(out.voltage.beta, (b - d) / std::sqrt(3.0F), 1e-5F);
    for (const auto width : out.duty_ticks) {
        EXPECT_EQ(width % 2, 0U);
        EXPECT_GE(width, c.minimum_duty_ticks);
        EXPECT_LE(width, c.maximum_duty_ticks);
    }
}
TEST(ModulationControl, RequestedVoltageScalesCoherentlyAtPulseLimit) {
    const auto c = profile();
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {100, 30}, 24, &out), NX_SUCCESS);
    EXPECT_TRUE(out.limited);
    EXPECT_NEAR(out.voltage.beta / out.voltage.alpha, 0.3F, 0.01F);
}
TEST(ModulationControl, ThreeShuntChoosesObservableTwoPhasesAtHighDuty) {
    auto c = profile();
    c.aperture_ticks = 60;
    c.conversion_ticks = 65;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {100, 0}, 24, &out), NX_SUCCESS);
    EXPECT_EQ(out.samples[0].phase_mask, 6);
    EXPECT_EQ(out.samples[0].switching_vector, 4);
    c.topology = NX_MODULATION_TWO_SHUNT;
    c.sensor_mask = 3;
    EXPECT_EQ(nx_modulation_plan(&c, {100, 0}, 24, &out), NX_ERROR_UNSUPPORTED);
}
TEST(ModulationControl, ThreeSimultaneousValuesRequireAllThreeLowSides) {
    auto c = profile();
    c.samples_per_trigger = 3;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {8, 3}, 24, &out), NX_SUCCESS);
    EXPECT_EQ(out.samples[0].phase_mask, 7);
    EXPECT_EQ(out.samples[0].switching_vector, 0);
}
TEST(ModulationControl, EdgeAlignedPlanUsesSameLogicalFullCarrierContract) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {4, 3}, 24, &out), NX_SUCCESS);
    for (const auto start : out.start_ticks)
        EXPECT_EQ(start, 0U);
    EXPECT_GT(out.samples[0].tick, 0U);
}
TEST(ModulationControl, SingleShuntNeedsTwoIndependentActiveVectors) {
    auto c = profile();
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {8, 5}, 24, &out), NX_SUCCESS);
    ASSERT_EQ(out.sample_count, 2);
    EXPECT_NE(out.samples[0].phase_mask, out.samples[1].phase_mask);
    EXPECT_LT(out.samples[0].tick, out.samples[1].tick);
    EXPECT_GE(out.samples[1].tick - out.samples[0].tick,
              c.conversion_ticks + c.irq_ticks + c.rearm_ticks);
    for (const auto& sample : out.samples) {
        EXPECT_GT(sample.switching_vector, 0);
        EXPECT_LT(sample.switching_vector, 7);
        EXPECT_EQ(sample.switching_vector,
                  vector_at(out, c.period_ticks, sample.tick));
    }
}
TEST(ModulationControl, UnobservableSingleShuntDoesNotPublishCandidate) {
    auto c = profile();
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    nx_modulation_output_t out = {};
    out.duty_ticks[0] = 99;
    const auto before = out;
    EXPECT_EQ(nx_modulation_plan(&c, {0, 0}, 24, &out), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}
TEST(ModulationControl, SingleShuntCanMoveFirstApertureToAvoidAdcCollision) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    c.conversion_ticks = 160;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {1.68F, 2.632717F}, 24, &out), NX_SUCCESS);
    ASSERT_EQ(out.sample_count, 2);
    EXPECT_GE(out.samples[1].tick - out.samples[0].tick,
              c.conversion_ticks + c.irq_ticks + c.rearm_ticks);
}
TEST(ModulationControl, ExplicitFixedPhaseShiftPreservesAverageVoltage) {
    auto c = profile();
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    c.single_shunt_shift_ticks = 20;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_plan(&c, {0, 0}, 24, &out), NX_SUCCESS);
    EXPECT_TRUE(out.phase_shifted);
    EXPECT_FLOAT_EQ(out.voltage.alpha, 0);
    EXPECT_FLOAT_EQ(out.voltage.beta, 0);
    for (const auto width : out.duty_ticks)
        EXPECT_EQ(width, 500U);
    for (const auto& sample : out.samples)
        EXPECT_EQ(sample.switching_vector,
                  vector_at(out, c.period_ticks, sample.tick));
}
TEST(ModulationControl, EverySectorKeepsAperturesAndCommitInsideBudget) {
    const auto c = profile();
    for (unsigned sector = 0; sector != 12; ++sector) {
        const float angle = static_cast<float>(sector) * 0.5235987756F;
        nx_modulation_output_t out = {};
        ASSERT_EQ(nx_modulation_plan(
                      &c, {9 * std::cos(angle), 9 * std::sin(angle)}, 24, &out),
                  NX_SUCCESS);
        const auto& sample = out.samples[0];
        EXPECT_GE(sample.tick, sample.window_begin);
        EXPECT_LE(sample.tick + c.aperture_ticks, sample.window_end);
        EXPECT_LT(sample.tick + c.conversion_ticks + c.irq_ticks +
                      c.compute_ticks,
                  c.commit_before_ticks);
        EXPECT_EQ(sample.switching_vector,
                  vector_at(out, c.period_ticks, sample.tick));
        unsigned lows = 0;
        for (unsigned phase = 0; phase != 3; ++phase)
            if ((sample.switching_vector & (1U << (2U - phase))) == 0)
                lows |= 1U << phase;
        EXPECT_EQ(sample.phase_mask & lows, sample.phase_mask);
    }
}
TEST(ModulationControl, WideBudgetArithmeticRejectsWithoutWrap) {
    auto c = profile();
    c.deadtime_ticks = UINT32_MAX;
    c.settling_ticks = 100;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    c = profile();
    c.compute_ticks = UINT32_MAX;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    c = profile();
    c.period_ticks = (1U << 24) + 1U;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    c = profile();
    c.minimum_duty_ticks = 51;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
}
TEST(ModulationControl, InputAndOutputAliasesRejectWithoutMutation) {
    auto c = profile();
    const auto before = c;
    EXPECT_EQ(nx_modulation_plan(&c, {0, 0}, 24,
                                 reinterpret_cast<nx_modulation_output_t*>(&c)),
              NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(&c, &before, sizeof(c)), 0);
    nx_modulation_output_t out = {};
    EXPECT_EQ(nx_modulation_plan(&c, {NAN, 0}, 24, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_modulation_plan(&c, {0, 0}, 0, &out), NX_ERROR_INVALID);
}
TEST(ModulationControl, DirectProfilesHaveExplicitTopologyAdmission) {
    auto c = profile();
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {0, 0}, 24, &out), NX_SUCCESS);
    EXPECT_EQ(out.sample_count, 1);
    EXPECT_EQ(nx_modulation_bus_plan(&c, {0, 0}, 24, &out), NX_ERROR_INVALID);
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    ASSERT_EQ(nx_modulation_bus_plan(&c, {8, 5}, 24, &out), NX_SUCCESS);
    EXPECT_EQ(out.sample_count, 2);
    EXPECT_EQ(nx_modulation_phase_plan(&c, {8, 5}, 24, &out), NX_ERROR_INVALID);
}
TEST(ModulationControl, ProviderCaptureSlotRestrictsCenterCarrierHalf) {
    auto c = profile();
    c.capture_begin_ticks = 600;
    c.capture_end_ticks = 900;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {100, 0}, 24, &out), NX_SUCCESS);
    EXPECT_GE(out.samples[0].tick, c.capture_begin_ticks);
    EXPECT_LE(out.samples[0].tick + c.conversion_ticks + c.irq_ticks +
                  c.rearm_ticks,
              c.capture_end_ticks);
}
TEST(ModulationControl, BothSingleShuntCapturesBelongToProviderSlot) {
    auto c = profile();
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    c.capture_begin_ticks = 600;
    c.capture_end_ticks = 900;
    nx_modulation_output_t out = {};
    ASSERT_EQ(nx_modulation_bus_plan(&c, {8, 5}, 24, &out), NX_SUCCESS);
    for (const auto& sample : out.samples) {
        EXPECT_GE(sample.tick, c.capture_begin_ticks);
        EXPECT_LE(sample.tick + c.conversion_ticks + c.irq_ticks +
                      c.rearm_ticks,
                  c.capture_end_ticks);
    }
}
TEST(ModulationControl, InvalidOrInsufficientCaptureSlotsReject) {
    auto c = profile();
    c.capture_begin_ticks = 500;
    c.capture_end_ticks = 510;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    c.capture_end_ticks = 1001;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    c.capture_end_ticks = 499;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    c.capture_begin_ticks = UINT32_MAX;
    c.capture_end_ticks = 0;
    EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
}

TEST(ModulationControl, ExactOddWidthRetainsTheOnlyObservableTick) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    c.period_ticks = c.commit_before_ticks = 1U << 24;
    c.minimum_duty_ticks = (1U << 22) + 1;
    c.maximum_duty_ticks = 3U * (1U << 22) + 1;
    constexpr uint32_t middle = (1U << 23) + 1;
    c.deadtime_ticks = c.settling_ticks = c.aperture_ticks = 1;
    c.conversion_ticks = c.compute_ticks = 1;
    c.irq_ticks = c.rearm_ticks = 0;
    c.capture_end_ticks = middle + 3;
    c.samples_per_trigger = 3;
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {0, -0.0F}, 24, &out), NX_SUCCESS);
    for (auto width : out.duty_ticks)
        EXPECT_EQ(width, middle);
    EXPECT_EQ(out.samples[0].tick, middle + 2);
    const auto before = out;
    --c.capture_end_ticks;
    EXPECT_EQ(nx_modulation_phase_plan(&c, {0, 0}, 24, &out),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, HalfQuantumRoundsUpForEachCarrierShape) {
    auto c = profile();
    nx_modulation_output_t out{};
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    c.minimum_duty_ticks = 51;
    ASSERT_EQ(nx_modulation_plan(&c, {0, 0}, 24, &out), NX_SUCCESS);
    for (auto width : out.duty_ticks)
        EXPECT_EQ(width, 501U);
    c.alignment = NX_MODULATION_CENTER_ALIGNED;
    c.minimum_duty_ticks = 50;
    c.maximum_duty_ticks = 952;
    ASSERT_EQ(nx_modulation_plan(&c, {0, 0}, 24, &out), NX_SUCCESS);
    for (unsigned i = 0; i < 3; ++i) {
        EXPECT_EQ(out.duty_ticks[i], 502U);
        EXPECT_EQ(out.start_ticks[i], 749U);
    }
}

TEST(ModulationControl, MidpointPreservesTheSignOfTinyPhaseOffsets) {
    auto c = profile();
    c.maximum_duty_ticks = 952;
    c.samples_per_trigger = 3;
    nx_modulation_output_t out{};
    constexpr float tiny = std::numeric_limits<float>::denorm_min();
    for (float bus : {24.0F, 0x1p60F, std::numeric_limits<float>::max()}) {
        for (float x : {tiny, 0x1p-125F, 0x1p-100F}) {
            for (float a : {x, -x}) {
                ASSERT_EQ(nx_modulation_phase_plan(&c, {a, 0}, bus, &out),
                          NX_SUCCESS);
                /* Exact widths are 501 +/- 750*a/bus. Even a double cannot
                 * retain these offsets after adding the common mode. */
                EXPECT_EQ(out.duty_ticks[0], a > 0 ? 502U : 500U);
                EXPECT_EQ(out.duty_ticks[1], a > 0 ? 500U : 502U);
                EXPECT_EQ(out.duty_ticks[2], a > 0 ? 500U : 502U);
                ASSERT_EQ(nx_modulation_phase_plan(&c, {0, a}, bus, &out),
                          NX_SUCCESS);
                EXPECT_EQ(out.duty_ticks[0], 502U);
                EXPECT_EQ(out.duty_ticks[1], a > 0 ? 502U : 500U);
                EXPECT_EQ(out.duty_ticks[2], a > 0 ? 500U : 502U);
            }
        }
    }
}

TEST(ModulationControl, MixedMagnitudesRetainTheMiddlePhasePolarity) {
    auto c = profile();
    c.maximum_duty_ticks = 952;
    nx_modulation_output_t out{};
    constexpr float tiny = std::numeric_limits<float>::denorm_min();
    for (float bus : {24.0F, std::numeric_limits<float>::max()}) {
        for (float a : {-tiny, tiny}) {
            ASSERT_EQ(nx_modulation_phase_plan(&c, {a, 1}, bus, &out),
                      NX_SUCCESS);
            EXPECT_EQ(out.duty_ticks[0], a > 0 ? 502U : 500U);
        }
    }
}

TEST(ModulationControl, NonzeroBetaDecidesAnOtherwiseExactHalfQuantum) {
    auto c = profile();
    constexpr float a = 0x1.800002p0F;
    nx_modulation_output_t out{};
    for (float b : {std::numeric_limits<float>::denorm_min(), 0x1p-60F}) {
        for (float beta : {-b, b}) {
            ASSERT_EQ(nx_modulation_phase_plan(&c, {a, beta}, 2 * a, &out),
                      NX_SUCCESS);
            EXPECT_EQ(out.duty_ticks[0], 876U);
            EXPECT_EQ(out.duty_ticks[1], beta < 0 ? 124U : 126U);
            EXPECT_EQ(out.duty_ticks[2], beta > 0 ? 124U : 126U);
            ASSERT_EQ(nx_modulation_phase_plan(&c, {-a, beta}, 2 * a, &out),
                      NX_SUCCESS);
            EXPECT_EQ(out.duty_ticks[0], 124U);
            EXPECT_EQ(out.duty_ticks[1], beta < 0 ? 874U : 876U);
            EXPECT_EQ(out.duty_ticks[2], beta > 0 ? 874U : 876U);
        }
    }
    c.period_ticks = c.commit_before_ticks = 1024;
    c.minimum_duty_ticks = 128;
    c.maximum_duty_ticks = 896;
    ASSERT_EQ(nx_modulation_phase_plan(&c, {a, 0}, 2 * a, &out), NX_SUCCESS);
    EXPECT_FALSE(out.limited);
    ASSERT_EQ(nx_modulation_phase_plan(&c, {a, 0x1p-60F}, 2 * a, &out),
              NX_SUCCESS);
    EXPECT_TRUE(out.limited);
}

TEST(ModulationControl, IrrationalSpanDistinguishesBothSidesOfAQuantum) {
    struct Adjacent {
        uint32_t period;
        float beta;
        float bus;
        uint32_t mid;
        uint32_t offset;
        bool over;
    };
    /* Pell pairs satisfy u^2 - 3*v^2 = 1 or -2. The sign determines
     * which side of the odd tick the irrational offset falls on. */
    constexpr Adjacent cases[] = {
        {3060, 0x1.c657dp+3F, 0x1.bd9b04p+4F, 1530, 1351, false},
        {34, 0x1.349bbp+2F, 0x1.c658a4p+4F, 18, 5, true}};
    auto c = profile();
    c.aperture_ticks = c.conversion_ticks = c.compute_ticks = 1;
    c.deadtime_ticks = c.settling_ticks = c.irq_ticks = c.rearm_ticks = 0;
    c.samples_per_trigger = 3;
    nx_modulation_output_t out{};
    for (const auto& test : cases) {
        c.period_ticks = c.commit_before_ticks = test.period;
        c.minimum_duty_ticks = 4;
        c.maximum_duty_ticks = 2 * test.mid - 4;
        for (float alpha : {0.0F, 0.25F * test.beta}) {
            ASSERT_EQ(nx_modulation_phase_plan(&c, {alpha, test.beta}, test.bus,
                                               &out),
                      NX_SUCCESS);
            const uint32_t delta =
                test.over ? test.offset + 1 : test.offset - 1;
            EXPECT_EQ(out.duty_ticks[1], test.mid + delta);
            EXPECT_EQ(out.duty_ticks[2], test.mid - delta);
        }
        c.minimum_duty_ticks = ((test.period / 2) | 1U) - test.offset;
        c.maximum_duty_ticks = c.minimum_duty_ticks + 2 * test.offset;
        ASSERT_EQ(nx_modulation_phase_plan(&c, {0, test.beta}, test.bus, &out),
                  NX_SUCCESS);
        EXPECT_EQ(out.limited, test.over);
    }
    c.period_ticks = c.commit_before_ticks = 328;
    c.minimum_duty_ticks = 4;
    c.maximum_duty_ticks = 324;
    constexpr float bus = 0x1.bb5204p+4F;
    constexpr nx_motor_ab_t request{bus / 4, 0x1.5d978p-1F};
    ASSERT_EQ(nx_modulation_phase_plan(&c, request, bus, &out), NX_SUCCESS);
    EXPECT_EQ(out.duty_ticks[0], 228U);
    EXPECT_EQ(out.duty_ticks[1], 112U);
    EXPECT_EQ(out.duty_ticks[2], 100U);
    c.minimum_duty_ticks = 100;
    c.maximum_duty_ticks = 230;
    ASSERT_EQ(nx_modulation_phase_plan(&c, request, bus, &out), NX_SUCCESS);
    EXPECT_FALSE(out.limited);
}

TEST(ModulationControl, LargeCarrierRoundingChecksTheAdjacentBoundary) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    c.samples_per_trigger = 3;
    c.period_ticks = c.commit_before_ticks = 16664892;
    c.minimum_duty_ticks = 50;
    c.maximum_duty_ticks = 16664842;
    c.aperture_ticks = c.conversion_ticks = c.compute_ticks = 1;
    c.deadtime_ticks = c.settling_ticks = c.irq_ticks = c.rearm_ticks = 0;
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {-0x1.8b253ap+3F, 0}, 0x1.7d6ddap+4F,
                                       &out),
              NX_SUCCESS);
    EXPECT_EQ(out.duty_ticks[0], 1858384U);
    EXPECT_EQ(out.duty_ticks[1], 14806509U);
    EXPECT_EQ(out.duty_ticks[2], 14806509U);
    EXPECT_EQ(out.samples[0].tick, 15735699U);
    const auto before = out;
    c.capture_end_ticks = 14806509;
    EXPECT_EQ(nx_modulation_phase_plan(&c, {-0x1.8b253ap+3F, 0}, 0x1.7d6ddap+4F,
                                       &out),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, SignedNonzeroHalfWidthsAlwaysRoundUp) {
    const auto c = profile();
    nx_modulation_output_t out{};
    unsigned cases = 0;
    for (int bus = 1; bus < 100; ++bus) {
        for (int a = -60; a <= 60; ++a) {
            /* With beta zero, the two exact offsets are +/- 3*P*a/(4*bus).
             * Select odd integer offsets strictly below clipping. */
            const int offset = 750 * a / bus;
            if (offset * bus != 750 * a || std::abs(offset) >= 450 ||
                offset % 2 == 0)
                continue;
            ++cases;
            ASSERT_EQ(nx_modulation_phase_plan(&c, {static_cast<float>(a), 0},
                                               static_cast<float>(bus), &out),
                      NX_SUCCESS);
            EXPECT_EQ(out.duty_ticks[0], static_cast<uint32_t>(501 + offset));
            EXPECT_EQ(out.duty_ticks[1], static_cast<uint32_t>(501 - offset));
            EXPECT_EQ(out.duty_ticks[2], static_cast<uint32_t>(501 - offset));
        }
    }
    EXPECT_EQ(cases, 220U);
}

TEST(ModulationControl, UniformVoltageScalingPreservesHalfWidthDecisions) {
    auto c = profile();
    nx_modulation_output_t out{};
    constexpr float tiny = std::numeric_limits<float>::denorm_min();
    for (float scale : {1.0F, 0x1p-124F, tiny}) {
        ASSERT_EQ(nx_modulation_phase_plan(&c, {scale, 0}, 10 * scale, &out),
                  NX_SUCCESS);
        EXPECT_EQ(out.duty_ticks[0], 576U);
        EXPECT_EQ(out.duty_ticks[1], 426U);
        EXPECT_EQ(out.duty_ticks[2], 426U);
        ASSERT_EQ(nx_modulation_phase_plan(&c, {scale, 0}, 8 * scale, &out),
                  NX_SUCCESS);
        EXPECT_EQ(out.duty_ticks[0], 594U);
        EXPECT_EQ(out.duty_ticks[1], 406U);
        EXPECT_EQ(out.duty_ticks[2], 406U);
    }
    const auto before = out;
    c.minimum_duty_ticks = 498;
    c.maximum_duty_ticks = 500;
    EXPECT_EQ(nx_modulation_phase_plan(&c, {tiny, 0}, tiny, &out),
              NX_ERROR_EXHAUSTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, RoundedPulseControlsTheExactAdcReleaseBoundary) {
    auto c = profile();
    c.samples_per_trigger = 3;
    c.capture_end_ticks = 305;
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {1, 0}, 10, &out), NX_SUCCESS);
    /* A falls at 288. Earliest sampling is 293, releasing the ADC at 305. */
    EXPECT_EQ(out.samples[0].tick, 293U);
    const auto before = out;
    --c.capture_end_ticks;
    EXPECT_EQ(nx_modulation_phase_plan(&c, {1, 0}, 10, &out),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, ExtremeFiniteOverdriveRetainsVoltageDirection) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {1e36F, 0}, 1e-12F, &out),
              NX_SUCCESS);
    EXPECT_TRUE(out.limited);
    EXPECT_EQ(out.duty_ticks[0], 950U);
    EXPECT_EQ(out.duty_ticks[1], 50U);
    EXPECT_EQ(out.duty_ticks[2], 50U);
    EXPECT_NEAR(out.voltage.alpha, 6e-13F, 1e-19F);
    EXPECT_FLOAT_EQ(out.voltage.beta, 0.0F);
}

TEST(ModulationControl, DirectTopologyRejectionPrecedesNumericOverflow) {
    auto c = profile();
    const float f = std::numeric_limits<float>::max();
    nx_modulation_output_t out{};
    out.duty_ticks[2] = 123;
    const auto before = out;
    EXPECT_EQ(nx_modulation_bus_plan(&c, {f, f}, 24, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_modulation_plan(&c, {f, f}, 24, &out), NX_ERROR_EXHAUSTED);
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    EXPECT_EQ(nx_modulation_phase_plan(&c, {f, f}, 24, &out), NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

void compare_projections(nx_modulation_alignment_t alignment) {
    auto c = profile();
    c.alignment = alignment;
    const double quantum = alignment == NX_MODULATION_CENTER_ALIGNED ? 2 : 1;
    c.period_ticks = c.commit_before_ticks = 1U << 24;
    c.minimum_duty_ticks = 150000;
    c.maximum_duty_ticks = 15600000;
    c.samples_per_trigger = 3;
    nx_modulation_output_t out{};
    double worst = 0;
    for (int i = -120; i <= 120; ++i) {
        for (int j = -120; j <= 120; ++j) {
            const nx_motor_ab_t v{static_cast<float>(i) * 0.125F,
                                  static_cast<float>(j) * 0.125F};
            ASSERT_EQ(nx_modulation_phase_plan(&c, v, 24, &out), NX_SUCCESS);
            std::array<double, 3> phase{};
            for (size_t k = 0; k < 3; ++k) {
                const double angle =
                    static_cast<double>(k) * 2 * std::acos(-1.0) / 3;
                phase[k] = v.alpha * std::cos(angle) + v.beta * std::sin(angle);
            }
            const auto [low, high] =
                std::minmax_element(phase.begin(), phase.end());
            double gain = c.period_ticks / 24.0;
            if (*high != *low)
                gain = std::min(gain,
                                (c.maximum_duty_ticks - c.minimum_duty_ticks) /
                                    (*high - *low));
            const double middle =
                (c.minimum_duty_ticks + c.maximum_duty_ticks) * 0.5;
            for (size_t k = 0; k < 3; ++k) {
                const double ideal =
                    middle + gain * (phase[k] - (*high + *low) * 0.5);
                const double rounded = std::round(ideal / quantum) * quantum;
                worst = std::max(worst, std::abs(rounded - out.duty_ticks[k]));
            }
        }
    }
    EXPECT_LE(worst, 1.0);
}

TEST(ModulationControl, FullScaleWidthsMatchIndependentPhaseProjections) {
    compare_projections(NX_MODULATION_EDGE_ALIGNED);
}

TEST(ModulationControl, FullScaleCenteredWidthsMatchDoubleReference) {
    compare_projections(NX_MODULATION_CENTER_ALIGNED);
}

TEST(ModulationControl, LimitDetectionRetainsTheLastBitOfTheRequestedSpan) {
    auto c = profile();
    nx_modulation_output_t out{};
    for (float bus : {19.0F, 25.0F}) {
        const float nearest = static_cast<float>(0.6 * bus);
        for (float a : {std::nextafter(nearest, 0.0F), nearest,
                        std::nextafter(nearest, INFINITY)}) {
            ASSERT_EQ(nx_modulation_phase_plan(&c, {a, 0}, bus, &out),
                      NX_SUCCESS);
            EXPECT_EQ(out.limited, 1.5 * a > 0.9 * bus);
        }
    }
    c.period_ticks = c.commit_before_ticks = 1U << 24;
    c.minimum_duty_ticks = 150000;
    c.maximum_duty_ticks = 15600000;
    constexpr nx_motor_ab_t v{6.13146353F, 9.65933132F};
    ASSERT_EQ(nx_modulation_phase_plan(&c, v, 19.0711021F, &out), NX_SUCCESS);
    EXPECT_TRUE(out.limited);
    /* The saturated B width is 14868100.8869, an even count rounded down. */
    EXPECT_EQ(out.duty_ticks[1], 14868100U);
}

TEST(ModulationControl, SlotIsInclusiveAtReleaseButCommitIsStrict) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    /* Last falling edge at 500, stable from 505. Release at 517 and
     * computation complete at 525. The commit boundary is exclusive. */
    c.capture_end_ticks = 517;
    c.commit_before_ticks = 526;
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_phase_plan(&c, {0, 0}, 24, &out), NX_SUCCESS);
    EXPECT_EQ(out.samples[0].tick, 505U);
    const auto before = out;
    for (uint32_t deadline : {525U, 524U}) {
        c.commit_before_ticks = deadline;
        EXPECT_EQ(nx_modulation_phase_plan(&c, {0, 0}, 24, &out),
                  NX_ERROR_UNSUPPORTED);
    }
    c.commit_before_ticks = 526;
    --c.capture_end_ticks;
    EXPECT_EQ(nx_modulation_phase_plan(&c, {0, 0}, 24, &out),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, SingleShuntAdmitsOneExactRearmAndAperturePair) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    c.conversion_ticks = 150;
    c.rearm_ticks = 39;
    /* Quantized A/B/C widths 500/600/400 give active vectors AB and B.
     * Recovery forces the first sample to 405 or later. The second aperture
     * must end at or before 600. Their minimum separation is 191. */
    const nx_motor_ab_t v{0, 2.771281F};
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_bus_plan(&c, v, 24, &out), NX_SUCCESS);
    EXPECT_EQ(out.samples[0].tick, 405U);
    EXPECT_EQ(out.samples[1].tick, 596U);
    EXPECT_EQ(out.samples[0].phase_mask, 4U);
    EXPECT_EQ(out.samples[1].phase_mask, 2U);
    const auto before = out;
    ++c.rearm_ticks;
    EXPECT_EQ(nx_modulation_bus_plan(&c, v, 24, &out), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
    /* The first valid trigger would release the ADC at the next carrier. */
    c.rearm_ticks = 1000 - 405 - 150 - 2;
    ASSERT_EQ(nx_modulation_check(&c), NX_SUCCESS);
    EXPECT_EQ(nx_modulation_bus_plan(&c, v, 24, &out), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, StaticCarrierAndScanBudgetsRejectBeforePlanning) {
    struct Invalid {
        uint32_t nx_modulation_config_t::*field;
        uint32_t value;
    };
    const Invalid cases[] = {
        {&nx_modulation_config_t::period_ticks, 7},
        {&nx_modulation_config_t::minimum_duty_ticks, 0},
        {&nx_modulation_config_t::minimum_duty_ticks, 950},
        {&nx_modulation_config_t::maximum_duty_ticks, 1000},
        {&nx_modulation_config_t::aperture_ticks, 0},
        {&nx_modulation_config_t::conversion_ticks, 3},
        {&nx_modulation_config_t::compute_ticks, 0},
        {&nx_modulation_config_t::commit_before_ticks, 1001},
        {&nx_modulation_config_t::rearm_ticks, UINT32_MAX}};
    for (const auto& test : cases) {
        auto c = profile();
        c.*test.field = test.value;
        EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
    }
}

TEST(ModulationControl, ShuntProfilesAdmitOnlyRealSensorLayouts) {
    auto c = profile();
    for (auto topology : {NX_MODULATION_THREE_SHUNT, NX_MODULATION_TWO_SHUNT,
                          NX_MODULATION_SINGLE_SHUNT}) {
        c.topology = topology;
        for (uint8_t mask = 0; mask <= 8; ++mask) {
            c.sensor_mask = mask;
            for (uint8_t samples = 1; samples <= 3; ++samples) {
                c.samples_per_trigger = samples;
                const bool valid =
                    (topology == NX_MODULATION_THREE_SHUNT && mask == 7 &&
                     samples >= 2) ||
                    (topology == NX_MODULATION_TWO_SHUNT &&
                     (mask == 3 || mask == 5 || mask == 6) && samples == 2) ||
                    (topology == NX_MODULATION_SINGLE_SHUNT && mask == 0 &&
                     samples == 1);
                c.single_shunt_shift_ticks = 0;
                EXPECT_EQ(nx_modulation_check(&c),
                          valid ? NX_SUCCESS : NX_ERROR_INVALID);
                c.single_shunt_shift_ticks = c.period_ticks / 4 + 1;
                EXPECT_EQ(nx_modulation_check(&c), NX_ERROR_INVALID);
            }
        }
    }
}

TEST(ModulationControl, InvalidArgumentsNeverReplaceTheLastValidPlan) {
    auto c = profile();
    nx_modulation_output_t out{};
    ASSERT_EQ(nx_modulation_plan(&c, {8, 4}, 24, &out), NX_SUCCESS);
    const auto before = out;
    EXPECT_EQ(nx_modulation_check(nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_modulation_plan(nullptr, {0, 0}, 24, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_modulation_phase_plan(&c, {0, 0}, 24, nullptr),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_modulation_phase_plan(&c, {0, INFINITY}, 24, &out),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_modulation_phase_plan(&c, {0, 0}, NAN, &out),
              NX_ERROR_INVALID);
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    EXPECT_EQ(nx_modulation_bus_plan(&c, {1, 2}, 24, &out), NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}

TEST(ModulationControl, ShiftedEdgeCarrierWrapsAndPreservesActiveVectors) {
    auto c = profile();
    c.alignment = NX_MODULATION_EDGE_ALIGNED;
    c.topology = NX_MODULATION_SINGLE_SHUNT;
    c.sensor_mask = 0;
    c.samples_per_trigger = 1;
    nx_modulation_output_t out{};
    const nx_motor_ab_t v{0.1F, 0};
    ASSERT_EQ(nx_modulation_bus_plan(&c, v, 24, &out), NX_ERROR_UNSUPPORTED);
    c.single_shunt_shift_ticks = 20;
    ASSERT_EQ(nx_modulation_bus_plan(&c, v, 24, &out), NX_SUCCESS);
    ASSERT_TRUE(out.phase_shifted);
    EXPECT_EQ(out.start_ticks[0], 20U);
    EXPECT_EQ(out.start_ticks[1], 980U);
    EXPECT_EQ(out.start_ticks[2], 0U);
    for (const auto& sample : out.samples) {
        for (uint32_t i = sample.tick - c.deadtime_ticks - c.settling_ticks;
             i < sample.tick + c.aperture_ticks; ++i)
            EXPECT_EQ(vector_at(out, c.period_ticks, i),
                      sample.switching_vector);
    }
}
} /* namespace */
