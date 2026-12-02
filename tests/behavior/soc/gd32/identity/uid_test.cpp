/**
 * \file            uid_test.cpp
 * \brief           Verify GD32 physical identity publication and refusal paths
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "nexus/io/chip.h"
#include "nexus/io/chip_silicon.h"
#include "uid_model.h"
#include <array>
#include <gtest/gtest.h>

uint32_t gd32_test_uid[3] = {0x33221100U, 0x77665544U, 0xbbaa9988U};
static bool privileged = true;
extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}

uint32_t gd32_test_dbg_id, gd32_test_density;
static bool in_isr;
extern "C" bool nx_arch_in_isr(void) {
    return in_isr;
}

TEST(Gd32Uid, FullDebugCodeAndFactoryDensityDoNotImplyASiliconRevision) {
    gd32_test_dbg_id = UINT32_C(0xa17b35cf);
    gd32_test_density = (256U << 16U) | 128U;
    nx_silicon_identity_t observation{};
    ASSERT_EQ(nx_chip_silicon_source.read(nullptr, &observation), NX_SUCCESS);
    EXPECT_EQ(observation.device_id, gd32_test_dbg_id);
    EXPECT_EQ(observation.flash_bytes,
              (NX_GD32_DENSITY_SHIFT == 16U ? 256U : 128U) * 1024U);
    EXPECT_FALSE(observation.revision_known);
    nx_silicon_admission_t decision{};
    nx_silicon_admission_policy_t policy{};
    policy.device_id = observation.device_id;
    policy.flash_bytes = observation.flash_bytes;
    policy.allow_unreviewed = true;
    EXPECT_EQ(nx_silicon_preflight(&nx_chip_silicon_source, &policy, &decision),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(decision.revision, NX_SILICON_REVISION_NOT_OBSERVED);
    ++policy.device_id;
    EXPECT_EQ(nx_silicon_preflight(&nx_chip_silicon_source, &policy, &decision),
              NX_ERROR_IO);
    EXPECT_EQ(decision.revision, NX_SILICON_REVISION_DEVICE_MISMATCH);
}

TEST(Gd32Uid,
     SiliconObservationRejectsAliasedOrInvalidSourcesBeforePublishing) {
    nx_silicon_identity_t out{};
    out.device_id = 33U;
    gd32_test_density = 0U;
    EXPECT_EQ(nx_chip_silicon_source.read(nullptr, &out), NX_ERROR_IO);
    gd32_test_density = UINT32_MAX;
    EXPECT_EQ(nx_chip_silicon_source.read(nullptr, &out), NX_ERROR_IO);
    EXPECT_EQ(nx_chip_silicon_source.read(
                  nullptr,
                  reinterpret_cast<nx_silicon_identity_t*>(&gd32_test_dbg_id)),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_chip_silicon_source.read(
                  nullptr,
                  reinterpret_cast<nx_silicon_identity_t*>(&gd32_test_density)),
              NX_ERROR_INVALID);
    privileged = false;
    EXPECT_EQ(nx_chip_silicon_source.read(nullptr, &out), NX_ERROR_CONTEXT);
    privileged = true;
    in_isr = true;
    EXPECT_EQ(nx_chip_silicon_source.read(nullptr, &out), NX_ERROR_CONTEXT);
    in_isr = false;
    EXPECT_EQ(out.device_id, 33U);
}

TEST(Gd32Uid, SizeAndBytesAgreeAcrossUnalignedOutput) {
    size_t size = 0;
    ASSERT_EQ(nx_chip_uid_read(nullptr, 0, &size), NX_SUCCESS);
    ASSERT_EQ(size, 12U);
    std::array<uint8_t, 13> data{};
    ASSERT_EQ(nx_chip_uid_read(data.data() + 1, 12, &size), NX_SUCCESS);
    EXPECT_EQ(size, 12U);
    for (size_t i = 0; i < size; ++i) {
        EXPECT_EQ(data[i + 1], static_cast<unsigned>(i * 17));
    }
}

TEST(Gd32Uid, RejectsOverlapAndShortBuffersWithoutPublication) {
    alignas(size_t) std::array<uint8_t, 16> data{};
    size_t size = 93;
    EXPECT_EQ(nx_chip_uid_read(data.data(), 11, &size), NX_ERROR_OVERFLOW);
    EXPECT_EQ(nx_chip_uid_read(data.data(), 12,
                               reinterpret_cast<size_t*>(data.data())),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_chip_uid_read(gd32_test_uid, 12, &size), NX_ERROR_INVALID);
    EXPECT_EQ(nx_chip_uid_read(nullptr, 12, &size), NX_ERROR_INVALID);
    EXPECT_EQ(nx_chip_uid_read(data.data(), 12, nullptr), NX_ERROR_INVALID);
    EXPECT_EQ(size, 93U);
    EXPECT_EQ(data, (std::array<uint8_t, 16>{}));
}

TEST(Gd32Uid, UnprivilegedQueriesPreserveOutputsAndRevisionRemainsUnknown) {
    size_t size = 34;
    nx_chip_info_t info{};
    info.device_id = 0x55U;
    privileged = false;
    EXPECT_EQ(nx_chip_uid_read(nullptr, 0, &size), NX_ERROR_CONTEXT);
    EXPECT_EQ(nx_chip_info_read(&info), NX_ERROR_CONTEXT);
    privileged = true;
    EXPECT_EQ(nx_chip_info_read(&info), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(info.device_id, 0x55U);
    EXPECT_EQ(size, 34U);
}
