/**
 * \file            common_crc_test.cpp
 * \brief           CRC models and incremental updates
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-21
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/algorithms/crc.h"
#include <array>
#include <gtest/gtest.h>

namespace {
TEST(CommonCrc, CatalogueVectorsAndChunkedUpdateShareOneDefinition) {
    const char text[] = "123456789";
    const std::array<const nx_crc_model_t*, 3> models = {
        &nx_crc32_iso_hdlc, &nx_crc16_modbus, &nx_crc8_smbus};
    const std::array<uint32_t, 3> expected = {0xCBF43926U, 0x4B37U, 0xF4U};
    for (size_t index = 0; index < models.size(); ++index) {
        const auto* model = models[index];
        uint32_t state = model->initial;
        ASSERT_EQ(nx_crc_update(model, text, 3, &state), NX_SUCCESS);
        ASSERT_EQ(nx_crc_update(model, text + 3, 6, &state), NX_SUCCESS);
        uint32_t out = 0;
        EXPECT_EQ(nx_crc_finish(model, state, &out), NX_SUCCESS);
        EXPECT_EQ(out, expected[index]);
        const auto old = state;
        EXPECT_EQ(nx_crc_update(model, nullptr, 0, &state), NX_SUCCESS);
        EXPECT_EQ(state, old);
        EXPECT_EQ(nx_crc_update(model, nullptr, 1, &state), NX_ERROR_INVALID);
        EXPECT_EQ(state, old);
    }
    auto invalid = nx_crc8_smbus;
    invalid.width = 0;
    uint32_t state = 42;
    EXPECT_EQ(nx_crc_update(&invalid, text, 9, &state), NX_ERROR_INVALID);
    EXPECT_EQ(state, 42U);
}
} /* namespace */
