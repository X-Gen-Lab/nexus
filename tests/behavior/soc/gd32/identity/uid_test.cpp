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
#include "uid_model.h"
#include <array>
#include <gtest/gtest.h>

uint32_t gd32_test_uid[3] = {0x33221100U, 0x77665544U, 0xbbaa9988U};
static bool privileged = true;
extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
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
