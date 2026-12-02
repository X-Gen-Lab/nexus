/**
 * \file            debug_test.cpp
 * \brief           Explicit debug hold ownership on both register layouts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "model.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32/debug_hold.h"
#include <gtest/gtest.h>

extern "C" {
uint32_t gd_hold_value, gd_hold_reject, gd_hold_writes, gd_hold_irq;
bool gd_hold_privileged, gd_hold_isr;
void gd_hold_write(uint32_t value) {
    ++gd_hold_writes;
    EXPECT_EQ(gd_hold_irq, 1U);
    gd_hold_value =
        (gd_hold_value & gd_hold_reject) | (value & ~gd_hold_reject);
}
bool nx_arch_is_privileged(void) {
    return gd_hold_privileged;
}
bool nx_arch_in_isr(void) {
    return gd_hold_isr;
}
nx_arch_irq_state_t nx_arch_irq_save(void) {
    const auto previous = gd_hold_irq;
    gd_hold_irq = 1U;
    return {previous};
}
void nx_arch_irq_restore(nx_arch_irq_state_t previous) {
    gd_hold_irq = previous.value;
}
}

namespace {
class GdDebugHold : public testing::Test {
  protected:
    void SetUp() override {
        gd_hold_reject = 0U;
        gd_hold_privileged = true;
        gd_hold_isr = false;
        gd_hold_irq = 0U;
        ASSERT_EQ(nx_gd32_debug_hold_end(), NX_SUCCESS);
        gd_hold_value = 0U;
        gd_hold_writes = 0U;
    }
};
TEST_F(GdDebugHold, RestoresOnlyOwnedBitsAndPreservesOtherDebuggerSettings) {
    gd_hold_value = NX_MODEL_OTHER;
    ASSERT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_SUCCESS);
    EXPECT_EQ(gd_hold_value, NX_MODEL_OTHER | NX_MODEL_TIMEBASE);
    EXPECT_EQ(gd_hold_irq, 0U);
    EXPECT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_ERROR_BUSY);
    gd_hold_value &= ~NX_MODEL_OTHER;
    ASSERT_EQ(nx_gd32_debug_hold_end(), NX_SUCCESS);
    EXPECT_EQ(gd_hold_value, 0U);
    gd_hold_value = NX_MODEL_TIMEBASE;
    ASSERT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_debug_hold_end(), NX_SUCCESS);
    EXPECT_EQ(gd_hold_value, NX_MODEL_TIMEBASE);
}
TEST_F(GdDebugHold, InvalidContextAndUnsupportedMasksHaveNoSideEffects) {
    EXPECT_EQ(nx_gd32_debug_hold_begin(0U), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd32_debug_hold_begin(0x80U), NX_ERROR_INVALID);
    gd_hold_isr = true;
    EXPECT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE),
              NX_ERROR_CONTEXT);
    gd_hold_isr = false;
    gd_hold_privileged = false;
    EXPECT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE),
              NX_ERROR_CONTEXT);
    gd_hold_privileged = true;
#if defined(GD32F403)
    EXPECT_EQ(
        nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE | NX_GD32_DEBUG_RTC),
        NX_ERROR_UNSUPPORTED);
#else
    EXPECT_EQ(
        nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE | NX_GD32_DEBUG_RTC),
        NX_SUCCESS);
    EXPECT_EQ(gd_hold_value, NX_MODEL_TIMEBASE | NX_MODEL_RTC);
    EXPECT_EQ(nx_gd32_debug_hold_end(), NX_SUCCESS);
#endif
    EXPECT_EQ(gd_hold_value, 0U);
}
TEST_F(GdDebugHold, FailedAcquisitionRollsBackAndRestoresTheIncomingIrqMask) {
    gd_hold_irq = 1U;
    gd_hold_value = NX_MODEL_OTHER;
#if defined(GD32F403)
    gd_hold_reject = NX_MODEL_TIMEBASE;
    EXPECT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_ERROR_IO);
#else
    gd_hold_reject = NX_MODEL_RTC;
    EXPECT_EQ(
        nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE | NX_GD32_DEBUG_RTC),
        NX_ERROR_IO);
#endif
    EXPECT_EQ(gd_hold_value, NX_MODEL_OTHER);
    EXPECT_EQ(gd_hold_irq, 1U);
    gd_hold_reject = 0U;
    ASSERT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_debug_hold_end(), NX_SUCCESS);
    EXPECT_EQ(gd_hold_value, NX_MODEL_OTHER);
}
TEST_F(GdDebugHold, UnconfirmedRestoreRetainsOwnershipUntilRetry) {
    ASSERT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_SUCCESS);
    gd_hold_reject = NX_MODEL_TIMEBASE;
    EXPECT_EQ(nx_gd32_debug_hold_end(), NX_ERROR_IO);
    EXPECT_EQ(nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE), NX_ERROR_BUSY);
    gd_hold_reject = 0U;
    EXPECT_EQ(nx_gd32_debug_hold_end(), NX_SUCCESS);
    EXPECT_EQ(gd_hold_value, 0U);
}
} /* namespace */
