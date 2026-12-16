/**
 * \file            current_control_test.cpp
 * \brief           Calibrated current provenance and reconstruction contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-24
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/control/current.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>

namespace {
nx_current_calibration_t calibration() {
    nx_current_calibration_t c = {};
    c.identity = 42;
    c.revision = 3;
    c.maximum_code = 4095;
    c.maximum_skew_ticks = 10;
    c.maximum_current_a = 10;
    c.maximum_sum_a = 0.05F;
    for (unsigned i = 0; i != 3; ++i) {
        c.zero_code[i] = 2048;
        c.a_per_code[i] = 0.01F;
        c.direction[i] = 1;
    }
    return c;
}
nx_current_capture_t phase_capture() {
    nx_current_capture_t capture = {};
    capture.calibration_identity = 42;
    capture.calibration_revision = 3;
    capture.code[0] = 2148;
    capture.code[1] = capture.code[2] = 1998;
    capture.aperture_tick[0] = 100;
    capture.aperture_tick[1] = 102;
    capture.aperture_tick[2] = 105;
    capture.measured_mask = 7;
    capture.valid = true;
    return capture;
}
nx_current_bus_capture_t bus_capture() {
    nx_current_bus_capture_t capture = {};
    capture.calibration_identity = 42;
    capture.calibration_revision = 3;
    capture.code[0] = 2148;
    capture.code[1] = 2098;
    capture.aperture_tick[0] = 100;
    capture.aperture_tick[1] = 105;
    capture.switching_vector[0] = 4;
    capture.switching_vector[1] = 2;
    capture.valid = true;
    return capture;
}
template <typename Read> void expect_unchanged(nx_result_t error, Read read) {
    nx_phase_current_t out = {};
    out.phase_a[0] = 17;
    out.reference_tick = 29;
    out.measured_mask = 7;
    unsigned char saved[sizeof(out)];
    std::memcpy(saved, &out, sizeof(out));
    EXPECT_EQ(read(&out), error);
    EXPECT_EQ(std::memcmp(saved, &out, sizeof(out)), 0);
}
TEST(CurrentControl, IndependentSumCannotHideAnExactResidualByPhaseOrder) {
    auto c = calibration();
    auto capture = phase_capture();
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_convert(&c, &capture, out);
    };
    /* Each delta is one code. Adding the residual to either large phase
     * first loses it even though it is exactly representable in binary32. */
    constexpr float residue = 0x1p-25F;
    for (const float offset : {-residue, residue}) {
        float values[] = {-1, offset, 1};
        do {
            SCOPED_TRACE(::testing::Message() << values[0] << ", " << values[1]
                                              << ", " << values[2]);
            for (size_t i = 0; i < 3; ++i) {
                c.a_per_code[i] = std::fabs(values[i]);
                capture.code[i] = values[i] < 0 ? 2047U : 2049U;
            }
            c.maximum_sum_a = 0;
            expect_unchanged(NX_ERROR_IO, read);
            c.maximum_sum_a = residue;
            nx_phase_current_t out = {};
            ASSERT_EQ(read(&out), NX_SUCCESS);
            for (size_t i = 0; i < 3; ++i) {
                EXPECT_EQ(out.phase_a[i], values[i]);
            }
        } while (std::next_permutation(values, values + 3));
    }
}
TEST(CurrentControl, SumLimitIncludesEqualityButNotARoundedDownExcess) {
    auto c = calibration();
    auto capture = phase_capture();
    c.a_per_code[0] = 1;
    c.a_per_code[1] = 0.5F;
    c.a_per_code[2] = 0x1p-25F;
    c.maximum_sum_a = 0.5F;
    capture.code[0] = 2049;
    capture.code[1] = 2047;
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_convert(&c, &capture, out);
    };
    for (const int8_t polarity : {int8_t{1}, int8_t{-1}}) {
        for (auto& direction : c.direction) {
            direction = polarity;
        }
        nx_phase_current_t out = {};
        for (uint32_t code : {2047U, 2048U}) {
            capture.code[2] = code;
            ASSERT_EQ(read(&out), NX_SUCCESS);
        }
        capture.code[2] = 2049;
        expect_unchanged(NX_ERROR_IO, read);
    }
}
TEST(CurrentControl, SumNearFloatMaximumDistinguishesBothSidesOfARoundedTie) {
    auto c = calibration();
    auto capture = phase_capture();
    c.maximum_current_a = std::numeric_limits<float>::max();
    c.maximum_sum_a = std::nextafter(c.maximum_current_a, 0.0F);
    capture.code[2] = 2048;
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_convert(&c, &capture, out);
    };
    /* The spacing at the largest binary32 value is 2^104. Subtracting
     * half or one and a half spacings rounds to the same even neighbor. */
    for (size_t large = 0; large < 2; ++large) {
        const auto small = 1U - large;
        c.a_per_code[large] = c.maximum_current_a;
        capture.code[large] = 2047;
        capture.code[small] = 2049;
        for (const int8_t polarity : {int8_t{1}, int8_t{-1}}) {
            SCOPED_TRACE(::testing::Message()
                         << large << ", " << static_cast<int>(polarity));
            c.direction[large] = c.direction[small] = polarity;
            c.a_per_code[small] = 0x1p103F;
            expect_unchanged(NX_ERROR_IO, read);
            for (const float offset : {0x1p104F, 0x1.8p104F}) {
                c.a_per_code[small] = offset;
                nx_phase_current_t out = {};
                EXPECT_EQ(read(&out), NX_SUCCESS) << offset;
            }
        }
    }
}
TEST(CurrentControl, ThreeIndependentPhasesRetainIdentityAndApertureSpan) {
    const auto c = calibration();
    const auto capture = phase_capture();
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_convert(&c, &capture, &out), NX_SUCCESS);
    EXPECT_FLOAT_EQ(out.phase_a[0], 1);
    EXPECT_FLOAT_EQ(out.phase_a[1], -0.5F);
    EXPECT_FLOAT_EQ(out.phase_a[2], -0.5F);
    EXPECT_EQ(out.measured_mask, 7);
    EXPECT_EQ(out.reconstructed_mask, 0);
    EXPECT_EQ(out.reference_tick, 100U);
    EXPECT_EQ(out.skew_ticks, 5U);
}
TEST(CurrentControl, TwoPhasesReconstructWithoutClaimingSumDiagnostic) {
    auto c = calibration();
    c.maximum_sum_a = 0;
    auto capture = phase_capture();
    capture.measured_mask = 3;
    capture.code[1] = 2098;
    capture.code[2] = UINT32_MAX;
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_convert(&c, &capture, &out), NX_SUCCESS);
    EXPECT_FLOAT_EQ(out.phase_a[0], 1);
    EXPECT_FLOAT_EQ(out.phase_a[1], 0.5F);
    EXPECT_FLOAT_EQ(out.phase_a[2], -1.5F);
    EXPECT_EQ(out.measured_mask, 3);
    EXPECT_EQ(out.reconstructed_mask, 4);
}
TEST(CurrentControl, ReconstructedLimitRejectsAnExcessRoundedToEquality) {
    /* 1 +/- 2^-25 both round to 1 in binary32. Only the smaller magnitude
     * and exact equality satisfy the one-ampere limit. */
    size_t phases[] = {0, 1, 2};
    do {
        const auto large = phases[0];
        const auto small = phases[1];
        const auto missing = phases[2];
        auto c = calibration();
        c.maximum_current_a = c.a_per_code[large] = 1;
        c.a_per_code[small] = 0x1p-25F;
        auto capture = phase_capture();
        capture.measured_mask =
            static_cast<uint8_t>((1U << large) | (1U << small));
        capture.code[large] = 2049;
        const auto read = [&](nx_phase_current_t* out) {
            return nx_current_convert(&c, &capture, out);
        };
        for (const int8_t polarity : {int8_t{1}, int8_t{-1}}) {
            SCOPED_TRACE(::testing::Message() << large << ", " << small << ", "
                                              << static_cast<int>(polarity));
            c.direction[large] = c.direction[small] = polarity;
            for (const uint32_t code : {2047U, 2048U}) {
                capture.code[small] = code;
                nx_phase_current_t out = {};
                ASSERT_EQ(read(&out), NX_SUCCESS);
                EXPECT_EQ(out.phase_a[missing], -polarity);
                EXPECT_EQ(out.reconstructed_mask, 1U << missing);
            }
            capture.code[small] = 2049;
            expect_unchanged(NX_ERROR_IO, read);
        }
    } while (std::next_permutation(phases, phases + 3));
}
TEST(CurrentControl, AllMissingPhaseChoicesAndDirectionAreExplicit) {
    auto c = calibration();
    c.direction[1] = -1;
    auto capture = phase_capture();
    capture.code[1] = 2098;
    for (const auto mask : {uint8_t{3}, uint8_t{5}, uint8_t{6}}) {
        capture.measured_mask = mask;
        nx_phase_current_t out = {};
        ASSERT_EQ(nx_current_convert(&c, &capture, &out), NX_SUCCESS);
        EXPECT_NEAR(out.phase_a[0], 1, 1e-6F);
        EXPECT_NEAR(out.phase_a[1], -0.5F, 1e-6F);
        EXPECT_NEAR(out.phase_a[2], -0.5F, 1e-6F);
        EXPECT_EQ(out.reconstructed_mask, 7U ^ mask);
    }
}
TEST(CurrentControl, IndependentSumFailureDoesNotPublishPartialOutput) {
    const auto c = calibration();
    auto capture = phase_capture();
    capture.code[2] = 2098;
    nx_phase_current_t out = {};
    out.phase_a[0] = 99;
    const auto before = out;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_IO);
    EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
}
TEST(CurrentControl, SaturationAndReconstructedOvercurrentReject) {
    auto c = calibration();
    auto capture = phase_capture();
    nx_phase_current_t out = {};
    for (const uint32_t rail : {0U, 4095U, UINT32_MAX}) {
        capture.code[0] = rail;
        EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_OVERFLOW);
    }
    capture = phase_capture();
    capture.measured_mask = 3;
    capture.code[0] = capture.code[1] = 2648;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_IO);
}
TEST(CurrentControl, FiniteMeasurementsCanOverflowTheReconstruction) {
    auto c = calibration();
    auto capture = phase_capture();
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_convert(&c, &capture, out);
    };
    c.maximum_current_a = c.maximum_sum_a = std::numeric_limits<float>::max();
    for (size_t i = 0; i < 3; ++i) {
        c.a_per_code[i] = c.maximum_current_a;
        capture.code[i] = 2049;
    }
    expect_unchanged(NX_ERROR_IO, read);
    capture.measured_mask = 3;
    expect_unchanged(NX_ERROR_IO, read);
    capture.measured_mask = 7;
    capture.code[2] = 2047;
    nx_phase_current_t out = {};
    ASSERT_EQ(read(&out), NX_SUCCESS);
    EXPECT_EQ(out.phase_a[2], -c.maximum_current_a);
}
TEST(CurrentControl, CalibrationIdentityRevisionAndSkewCannotBeInvented) {
    const auto c = calibration();
    auto capture = phase_capture();
    nx_phase_current_t out = {};
    ++capture.calibration_identity;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
    capture = phase_capture();
    ++capture.calibration_revision;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
    capture = phase_capture();
    capture.aperture_tick[2] = 111;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
    capture.valid = false;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
}
TEST(CurrentControl, InvalidCalibrationAndMasksReject) {
    auto c = calibration();
    EXPECT_EQ(nx_current_calibration_check(&c), NX_SUCCESS);
    c.a_per_code[1] = NAN;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c = calibration();
    c.direction[0] = 0;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c = calibration();
    c.identity = 0;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c = calibration();
    auto capture = phase_capture();
    nx_phase_current_t out = {};
    for (unsigned mask = 0; mask <= UINT8_MAX; ++mask) {
        capture.measured_mask = static_cast<uint8_t>(mask);
        const bool valid = mask == 3 || mask == 5 || mask == 6 || mask == 7;
        EXPECT_EQ(nx_current_convert(&c, &capture, &out),
                  valid ? NX_SUCCESS : NX_ERROR_INVALID)
            << mask;
    }
}
TEST(CurrentControl, SensorRangeAndCalibrationAreValidatedBeforePublication) {
    auto c = calibration();
    c.maximum_code = 0xFFFFFF;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_SUCCESS);
    ++c.maximum_code;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c.maximum_code = 2;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c = calibration();
    c.revision = 0;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    for (float value : {NAN, INFINITY, -INFINITY, -1.0F, -0.0F}) {
        c = calibration();
        c.zero_code[1] = value;
        EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
        c = calibration();
        c.a_per_code[1] = value;
        EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
        c = calibration();
        c.maximum_current_a = value;
        EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
        c = calibration();
        c.maximum_sum_a = value;
        EXPECT_EQ(nx_current_calibration_check(&c),
                  value == 0 ? NX_SUCCESS : NX_ERROR_INVALID);
    }
    c = calibration();
    c.zero_code[0] = static_cast<float>(c.maximum_code);
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c.zero_code[0] = c.a_per_code[0] = 0;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
    c = calibration();
    const auto capture = phase_capture();
    for (float gain : {1.0F, std::numeric_limits<float>::max()}) {
        c.a_per_code[0] = gain;
        expect_unchanged(NX_ERROR_IO, [&](nx_phase_current_t* out) {
            return nx_current_convert(&c, &capture, out);
        });
    }
}
TEST(CurrentControl, RejectsMissingOrOverlappingStorage) {
    auto c = calibration();
    auto phase = phase_capture();
    auto dc = bus_capture();
    nx_phase_current_t out = {};
    EXPECT_EQ(nx_current_calibration_check(nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_convert(nullptr, &phase, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_convert(&c, nullptr, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_convert(&c, &phase, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_reconstruct_bus(nullptr, &dc, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_reconstruct_bus(&c, nullptr, &out), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_reconstruct_bus(&c, &dc, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_convert(&c, &phase,
                                 reinterpret_cast<nx_phase_current_t*>(&c)),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_reconstruct_bus(
                  &c, &dc, reinterpret_cast<nx_phase_current_t*>(&dc)),
              NX_ERROR_INVALID);
}
TEST(CurrentControl, SingleShuntReconstructsPositiveAndNegativeVectors) {
    const auto c = calibration();
    auto capture = bus_capture();
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_reconstruct_bus(&c, &capture, &out), NX_SUCCESS);
    EXPECT_NEAR(out.phase_a[0], 1, 1e-6F);
    EXPECT_NEAR(out.phase_a[1], 0.5F, 1e-6F);
    EXPECT_NEAR(out.phase_a[2], -1.5F, 1e-6F);
    EXPECT_EQ(out.measured_mask, 3);
    EXPECT_EQ(out.reconstructed_mask, 4);
    capture.code[0] = 1948;
    capture.code[1] = 1998;
    capture.switching_vector[0] = 3;
    capture.switching_vector[1] = 5;
    ASSERT_EQ(nx_current_reconstruct_bus(&c, &capture, &out), NX_SUCCESS);
    EXPECT_NEAR(out.phase_a[0], 1, 1e-6F);
    EXPECT_NEAR(out.phase_a[1], 0.5F, 1e-6F);
    EXPECT_NEAR(out.phase_a[2], -1.5F, 1e-6F);
}
TEST(CurrentControl, SingleShuntRejectsZeroAndDependentVectors) {
    const auto c = calibration();
    auto capture = bus_capture();
    nx_phase_current_t out = {};
    out.phase_a[0] = 99;
    const auto before = out;
    for (const auto vector :
         {uint8_t{0}, uint8_t{7}, uint8_t{4}, uint8_t{3}, uint8_t{8}}) {
        capture.switching_vector[1] = vector;
        EXPECT_EQ(nx_current_reconstruct_bus(&c, &capture, &out),
                  NX_ERROR_INVALID);
        EXPECT_EQ(std::memcmp(&out, &before, sizeof(out)), 0);
    }
}
TEST(CurrentControl, AllSwitchingPairsMatchTheIndependentDcProjection) {
    auto c = calibration();
    c.a_per_code[0] = 1.0F / 128;
    c.direction[0] = -1;
    /* For balanced phases (1, 2, -3) A the DC current is Sa + 2 Sb - 3 Sc.
     * Eliminate Ic in each row to test observability by the determinant. */
    const auto row = [](unsigned v) {
        const int sc = static_cast<int>(v & 1U);
        struct Row {
            int a;
            int b;
        };
        return Row{static_cast<int>(v >> 2) - sc,
                   static_cast<int>((v >> 1) & 1U) - sc};
    };
    auto capture = bus_capture();
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_reconstruct_bus(&c, &capture, out);
    };
    for (unsigned first = 0; first < 8; ++first) {
        for (unsigned second = 0; second < 8; ++second) {
            SCOPED_TRACE(::testing::Message() << first << ", " << second);
            capture.switching_vector[0] = static_cast<uint8_t>(first);
            capture.switching_vector[1] = static_cast<uint8_t>(second);
            const auto x = row(first);
            const auto y = row(second);
            if (x.a * y.b == x.b * y.a) {
                expect_unchanged(NX_ERROR_INVALID, read);
                continue;
            }
            unsigned measured = 0;
            for (size_t i = 0; i < 2; ++i) {
                const auto r = row(capture.switching_vector[i]);
                const int amps = r.a + 2 * r.b;
                capture.code[i] = static_cast<uint32_t>(2048 - 128 * amps);
                measured |= 1U << (std::abs(amps) - 1);
            }
            nx_phase_current_t out = {};
            ASSERT_EQ(read(&out), NX_SUCCESS);
            EXPECT_EQ(out.measured_mask, measured);
            EXPECT_EQ(out.reconstructed_mask, 7U ^ measured);
            EXPECT_EQ(out.phase_a[0], 1);
            EXPECT_EQ(out.phase_a[1], 2);
            EXPECT_EQ(out.phase_a[2], -3);
        }
    }
}
TEST(CurrentControl, DcProvenanceAndSecondObservationFailuresAreAtomic) {
    auto c = calibration();
    auto capture = bus_capture();
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_reconstruct_bus(&c, &capture, out);
    };
    capture.valid = false;
    expect_unchanged(NX_ERROR_STATE, read);
    capture = bus_capture();
    ++capture.calibration_identity;
    expect_unchanged(NX_ERROR_STATE, read);
    capture = bus_capture();
    --capture.calibration_revision;
    expect_unchanged(NX_ERROR_STATE, read);
    capture.calibration_revision = c.revision + 1U;
    expect_unchanged(NX_ERROR_STATE, read);
    capture = bus_capture();
    capture.code[1] = 0;
    expect_unchanged(NX_ERROR_OVERFLOW, read);
    capture = bus_capture();
    c.maximum_current_a = 1;
    expect_unchanged(NX_ERROR_IO, read);
    c = calibration();
    c.zero_code[0] = c.a_per_code[0] = 0;
    c.direction[0] = 0;
    expect_unchanged(NX_ERROR_INVALID, read);
}
TEST(CurrentControl, DcTimeBoundCoversThePairWithoutTickWrap) {
    const auto c = calibration();
    auto capture = bus_capture();
    const auto read = [&](nx_phase_current_t* out) {
        return nx_current_reconstruct_bus(&c, &capture, out);
    };
    capture.aperture_tick[0] = UINT32_MAX - 10;
    capture.aperture_tick[1] = UINT32_MAX;
    capture.skew_bound_ticks = 9;
    expect_unchanged(NX_ERROR_STATE, read);
    capture.skew_bound_ticks = 10;
    nx_phase_current_t out = {};
    ASSERT_EQ(read(&out), NX_SUCCESS);
    EXPECT_EQ(out.reference_tick, UINT32_MAX - 10);
    EXPECT_EQ(out.skew_ticks, 10U);
    capture.skew_bound_ticks = 11;
    expect_unchanged(NX_ERROR_STATE, read);
    capture.skew_bound_ticks = 0;
    capture.aperture_tick[1] = 0;
    expect_unchanged(NX_ERROR_STATE, read);
    capture.timing = NX_CURRENT_APERTURES_BOUNDED;
    expect_unchanged(NX_ERROR_STATE, read);
}
TEST(CurrentControl, TwoSampleTimeOrderingAndOverflowAreChecked) {
    const auto c = calibration();
    auto capture = bus_capture();
    nx_phase_current_t out = {};
    capture.aperture_tick[1] = capture.aperture_tick[0];
    EXPECT_EQ(nx_current_reconstruct_bus(&c, &capture, &out), NX_ERROR_STATE);
    capture.aperture_tick[1] = UINT32_MAX;
    EXPECT_EQ(nx_current_reconstruct_bus(&c, &capture, &out), NX_ERROR_STATE);
    capture = bus_capture();
    capture.code[1] = 4095;
    EXPECT_EQ(nx_current_reconstruct_bus(&c, &capture, &out),
              NX_ERROR_OVERFLOW);
}
TEST(CurrentControl, SeparateCalibrationsHaveNoSharedMutableState) {
    const auto first = calibration();
    auto second = first;
    second.identity = 84;
    second.a_per_code[0] = 0.02F;
    auto capture = phase_capture();
    capture.measured_mask = 3;
    nx_phase_current_t a = {}, b = {};
    ASSERT_EQ(nx_current_convert(&first, &capture, &a), NX_SUCCESS);
    capture.calibration_identity = second.identity;
    ASSERT_EQ(nx_current_convert(&second, &capture, &b), NX_SUCCESS);
    EXPECT_FLOAT_EQ(a.phase_a[0], 1);
    EXPECT_FLOAT_EQ(b.phase_a[0], 2);
}
TEST(CurrentControl, MissingPhaseCalibrationDoesNotInventAnUnusedSensor) {
    auto c = calibration();
    c.zero_code[2] = 0;
    c.a_per_code[2] = 0;
    c.direction[2] = 0;
    auto capture = phase_capture();
    capture.measured_mask = 3;
    capture.code[2] = UINT32_MAX;
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_calibration_check(&c), NX_SUCCESS);
    ASSERT_EQ(nx_current_convert(&c, &capture, &out), NX_SUCCESS);
    EXPECT_EQ(out.reconstructed_mask, 4);
    capture.measured_mask = 7;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_INVALID);
}
TEST(CurrentControl, BusCalibrationOnlyRequiresTheActualDcSensor) {
    auto c = calibration();
    for (unsigned phase = 1; phase != 3; ++phase) {
        c.zero_code[phase] = 0;
        c.a_per_code[phase] = 0;
        c.direction[phase] = 0;
    }
    const auto capture = bus_capture();
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_calibration_check(&c), NX_SUCCESS);
    ASSERT_EQ(nx_current_reconstruct_bus(&c, &capture, &out), NX_SUCCESS);
    EXPECT_EQ(out.measured_mask, 3);
    EXPECT_NEAR(out.phase_a[2], -1.5F, 1e-6F);
    c.zero_code[0] = 0;
    c.a_per_code[0] = 0;
    c.direction[0] = 0;
    EXPECT_EQ(nx_current_calibration_check(&c), NX_ERROR_INVALID);
}
TEST(CurrentControl, GroupBoundNeverInventsSequentialAperturePositions) {
    const auto c = calibration();
    auto capture = phase_capture();
    capture.timing = NX_CURRENT_APERTURES_BOUNDED;
    capture.reference_tick = 400;
    capture.skew_bound_ticks = 8;
    capture.aperture_tick[0] = UINT32_MAX;
    capture.aperture_tick[1] = 0;
    capture.aperture_tick[2] = UINT32_MAX;
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_convert(&c, &capture, &out), NX_SUCCESS);
    EXPECT_EQ(out.reference_tick, 400U);
    EXPECT_EQ(out.skew_ticks, 8U);
    EXPECT_EQ(out.timing, NX_CURRENT_APERTURES_BOUNDED);
    capture.skew_bound_ticks = 0;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
    capture.skew_bound_ticks = 11;
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
}
TEST(CurrentControl, DeclaredBoundCoversActualSpanAndIsNotNarrowed) {
    const auto c = calibration();
    auto capture = phase_capture();
    capture.skew_bound_ticks = 3;
    nx_phase_current_t out = {};
    EXPECT_EQ(nx_current_convert(&c, &capture, &out), NX_ERROR_STATE);
    capture.skew_bound_ticks = 8;
    ASSERT_EQ(nx_current_convert(&c, &capture, &out), NX_SUCCESS);
    EXPECT_EQ(out.reference_tick, 100U);
    EXPECT_EQ(out.skew_ticks, 8U);
    EXPECT_EQ(out.timing, NX_CURRENT_APERTURES_EXPLICIT);
}
TEST(CurrentControl, SingleShuntCanCarryAQualifiedGroupTimingBound) {
    const auto c = calibration();
    auto capture = bus_capture();
    capture.timing = NX_CURRENT_APERTURES_BOUNDED;
    capture.reference_tick = 400;
    capture.skew_bound_ticks = 7;
    capture.aperture_tick[0] = UINT32_MAX;
    capture.aperture_tick[1] = 0;
    nx_phase_current_t out = {};
    ASSERT_EQ(nx_current_reconstruct_bus(&c, &capture, &out), NX_SUCCESS);
    EXPECT_EQ(out.reference_tick, 400U);
    EXPECT_EQ(out.skew_ticks, 7U);
    EXPECT_EQ(out.timing, NX_CURRENT_APERTURES_BOUNDED);
}
} /* namespace */
