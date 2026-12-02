/**
 * \file            crc_test.cpp
 * \brief           Fixed-polynomial word CRC with real GD32 SPL and external
 * MMIO \author          Nexus Team \version         1.0.0 \date 2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "crc_model.h"
#include "gd_crc.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_crc_blocks.h"
#include <gtest/gtest.h>

namespace {
#if defined(GD32F403)
constexpr uint32_t gate_address = RCU + 0x14U;
constexpr uint32_t bit = 1U << 6U;
#else
constexpr uint32_t gate_address = RCU + 0x30U;
constexpr uint32_t bit = 1U << 12U;
#endif
uint32_t gate, ctrl, data, free_data, accumulator;
uint32_t pending, data_bus;
bool next_store, stored;
unsigned feeds, cycles, mask, resets;
bool live, deny_reset, deny_disable, masked_gate, handler;
nx_time_us_t ticks;
const uint32_t words[] = {0x01234567U, 0x89abcdefU};

uint32_t step_word(uint32_t value, uint32_t word) {
    value ^= word;
    for (unsigned i = 0; i < 32U; ++i)
        value = (value << 1U) ^ ((value >> 31U) ? 0x04c11db7U : 0U);
    return value;
}

void tick_ahb() {
    if (deny_disable)
        gate |= bit;
    if (masked_gate)
        gate &= ~bit;
    if ((ctrl & 1U) != 0U && !deny_reset) {
        ++resets;
        ctrl = 0U;
        accumulator = data = UINT32_MAX;
        cycles = 0U;
    }
    if (stored) {
        stored = false;
        EXPECT_EQ(cycles, 0U);
        pending = step_word(accumulator, data_bus);
        data = accumulator;
        cycles = 4U;
        ++feeds;
    }
    if (cycles != 0U && --cycles == 0U)
        accumulator = data = pending;
}

class GdWordCrc : public ::testing::Test {
  protected:
    nx_gd_crc_state_t state{};
    nx_crc_port_t face{&nx_gd_crc_ops, &state};
    uint32_t output = 0x76543210U;

    void SetUp() override {
        gate = 0x20U;
        ctrl = data = accumulator = cycles = feeds = mask = resets = 0U;
        free_data = 0xabU;
        ticks = 10U;
        deny_reset = deny_disable = masked_gate = handler = false;
        next_store = stored = false;
        live = true;
    }
};
} /* namespace */

extern "C" volatile uint32_t* nx_gd_test_crc_register(uint32_t address) {
    tick_ahb();
    if (address == gate_address)
        return &gate;
    EXPECT_TRUE((gate & bit) != 0U);
    if (address == CRC_BASE) {
        if (next_store) {
            next_store = false;
            stored = true;
            return &data_bus;
        }
        return &data;
    }
    if (address == CRC_BASE + 8U)
        return &ctrl;
    ADD_FAILURE() << "Unexpected CRC register " << address;
    return &free_data;
}
/* An lvalue-backed MMIO model cannot infer a write from a changed value.
 * Mark the bus direction, then call the real SPL function under its test name.
 */
extern "C" uint32_t nx_gd_test_spl_feed(uint32_t value);
extern "C" uint32_t crc_single_data_calculate(uint32_t value) {
    next_store = true;
    data_bus = ~value;
    return nx_gd_test_spl_feed(value);
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return handler;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return mask != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {mask++};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t token) {
    mask = token.value;
}
extern "C" void nx_arch_dsb(void) {
    tick_ahb();
}
#if defined(GD32F403)
extern "C" bool nx_gd403_system_ready(void) {
#else
extern "C" bool nx_gd32_system_ready(void) {
#endif
    return live;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return ticks++;
}

TEST_F(GdWordCrc, ComputesMsbFirstWordsAndEmptySeedWithoutTouchingFreeByte) {
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    EXPECT_EQ(nx_gd_crc_prepare(&state), NX_ERROR_STATE);
    ASSERT_EQ(nx_crc_port_compute(&face, words, 2U, NX_DEADLINE_NEVER, &output),
              NX_SUCCESS);
    EXPECT_EQ(output, 0x09eede06U);
    EXPECT_EQ(feeds, 2U);
    ASSERT_EQ(
        nx_crc_port_compute(&face, nullptr, 0U, NX_DEADLINE_NEVER, &output),
        NX_SUCCESS);
    EXPECT_EQ(output, UINT32_MAX);
    const uint32_t equal_to_seed = UINT32_MAX;
    ASSERT_EQ(nx_crc_port_compute(&face, &equal_to_seed, 1U, NX_DEADLINE_NEVER,
                                  &output),
              NX_SUCCESS);
    EXPECT_EQ(output, 0U);
    EXPECT_EQ(free_data, 0xabU);
    ASSERT_EQ(nx_gd_crc_close(&state), NX_SUCCESS);
    EXPECT_EQ(gate, 0x20U);
    EXPECT_EQ(nx_crc_port_compute(&face, words, 2U, NX_DEADLINE_NEVER, &output),
              NX_ERROR_STATE);
}

TEST_F(GdWordCrc, RejectsContextAliasingAndExpiredDeadlinesBeforeReset) {
    live = false;
    EXPECT_EQ(nx_gd_crc_prepare(&state), NX_ERROR_STATE);
    live = true;
    handler = true;
    EXPECT_EQ(nx_gd_crc_prepare(&state), NX_ERROR_CONTEXT);
    handler = false;
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    auto* mmio = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(CRC_BASE));
    EXPECT_EQ(nx_crc_port_compute(&face, mmio, 1U, NX_DEADLINE_NEVER, &output),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_crc_port_compute(&face, words, 2U, 10U, &output),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(output, 0x76543210U);
    EXPECT_EQ(accumulator, 0U);
    EXPECT_EQ(feeds, 0U);
}

TEST_F(GdWordCrc, ResetAndMidstreamDeadlineFailuresLeaveOutputUnchanged) {
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    deny_reset = true;
    EXPECT_EQ(nx_crc_port_compute(&face, words, 1U, NX_DEADLINE_NEVER, &output),
              NX_ERROR_IO);
    deny_reset = false;
    uint32_t many[40]{};
    EXPECT_EQ(nx_crc_port_compute(&face, many, 40U, ticks + 3U, &output),
              NX_ERROR_TIMEOUT);
    EXPECT_GT(feeds, 0U);
    EXPECT_LT(feeds, 40U);
    EXPECT_EQ(output, 0x76543210U);
    ASSERT_EQ(nx_crc_port_compute(&face, words, 1U, NX_DEADLINE_NEVER, &output),
              NX_SUCCESS);
    EXPECT_EQ(output, 0x468c380eU);
}

TEST_F(GdWordCrc, PreservesBorrowedGateAndRetriesFailedClockWrites) {
    masked_gate = true;
    EXPECT_EQ(nx_gd_crc_prepare(&state), NX_ERROR_IO);
    masked_gate = false;
    EXPECT_EQ(nx_gd_crc_close(&state), NX_SUCCESS);
    gate |= bit;
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    EXPECT_EQ(nx_gd_crc_close(&state), NX_SUCCESS);
    EXPECT_EQ(gate, 0x20U | bit);
    gate &= ~bit;
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    deny_disable = true;
    EXPECT_EQ(nx_gd_crc_close(&state), NX_ERROR_IO);
    EXPECT_TRUE(state.gate_owned);
    deny_disable = false;
    EXPECT_EQ(nx_gd_crc_close(&state), NX_SUCCESS);
    EXPECT_EQ(gate, 0x20U);
}

TEST_F(
    GdWordCrc,
    BlockBoundariesPreserveOneAccumulatorAndRejectEveryPartialTailBeforeReset) {
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    const uint32_t first = words[0], second = words[1];
    nx_gd_crc_block_t blocks[] = {
        {&first, sizeof(first)}, {nullptr, 0U}, {&second, sizeof(second)}};
    ASSERT_EQ(
        nx_gd_crc_compute_blocks(&face, blocks, 3U, NX_DEADLINE_NEVER, &output),
        NX_SUCCESS);
    EXPECT_EQ(output, 0x09eede06U);
    EXPECT_EQ(feeds, 2U);
    EXPECT_EQ(resets, 1U);
    for (size_t tail : {1U, 2U, 3U}) {
        blocks[2].bytes = tail;
        output = 0xabcdU;
        EXPECT_EQ(nx_gd_crc_compute_blocks(&face, blocks, 3U, NX_DEADLINE_NEVER,
                                           &output),
                  NX_ERROR_INVALID);
        EXPECT_EQ(output, 0xabcdU);
        EXPECT_EQ(data, 0x09eede06U);
        EXPECT_EQ(feeds, 2U);
        EXPECT_EQ(resets, 1U);
    }
    EXPECT_EQ(
        nx_gd_crc_compute_blocks(&face, nullptr, 0, NX_DEADLINE_NEVER, &output),
        NX_SUCCESS);
    EXPECT_EQ(output, UINT32_MAX);
    EXPECT_EQ(resets, 2U);
}
TEST_F(GdWordCrc, BlockMetadataAliasesAndFailedDeadlineDoNotPublishAResult) {
    ASSERT_EQ(nx_gd_crc_prepare(&state), NX_SUCCESS);
    const nx_gd_crc_block_t block{words, sizeof(words)};
    EXPECT_EQ(nx_gd_crc_compute_blocks(&face, &block, SIZE_MAX,
                                       NX_DEADLINE_NEVER, &output),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_gd_crc_compute_blocks(&face, &block, 1U, NX_DEADLINE_NEVER,
                                 reinterpret_cast<uint32_t*>(
                                     const_cast<nx_gd_crc_block_t*>(&block))),
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd_crc_compute_blocks(&face, &block, 1U, ticks, &output),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(output, 0x76543210U);
    EXPECT_EQ(feeds, 0U);
}
