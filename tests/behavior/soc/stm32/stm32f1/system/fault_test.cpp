/**
 * \file            fault_test.cpp
 * \brief           Exact fault sample and retained publication contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "fault_model.h"
#include "nexus/soc/stm32f103rb_fault.h"
#include <gtest/gtest.h>

SCB_Type f103_fault_scb{};
alignas(8) f103_fault_memory_t f103_fault_memory{};
static unsigned stack_reads;
static bool privileged;

extern "C" uint32_t f103_fault_read_word(const volatile uint32_t* frame,
                                         size_t index) {
    ++stack_reads;
    return frame[index];
}

extern "C" bool f103_fault_privileged(void) {
    return privileged;
}

class F103Fault : public testing::Test {
  protected:
    static nx_stm32f103rb_fault_stack_t stack() {
        const uintptr_t start =
            reinterpret_cast<uintptr_t>(f103_fault_memory.frame);
        return {start, start, start + sizeof(f103_fault_memory.frame)};
    }

    void SetUp() override {
        f103_fault_memory = {};
        stack_reads = 0U;
        privileged = true;
        f103_fault_scb.CFSR = 0U;
        f103_fault_scb.HFSR = SCB_HFSR_FORCED_Msk;
        f103_fault_scb.ICSR = 3U;
        f103_fault_scb.SHCSR = SCB_SHCSR_BUSFAULTENA_Msk;
        f103_fault_scb.MMFAR = 0x20000101U;
        f103_fault_scb.BFAR = 0x40000402U;
        f103_fault_scb.AFSR = UINT32_MAX;
        f103_fault_scb.DFSR = UINT32_MAX;
    }
};

TEST_F(F103Fault, SamplesOnlyDocumentedStatusAndRetainsFirstCommit) {
    f103_fault_scb.CFSR = SCB_CFSR_BFARVALID_Msk;
    ASSERT_EQ(nx_stm32f103rb_fault_capture(&f103_fault_storage, 17U, 31U,
                                           0xfffffff9U),
              NX_SUCCESS);
    f103_fault_scb.CFSR = 0U;
    EXPECT_EQ(nx_stm32f103rb_fault_capture(&f103_fault_storage, 18U, 99U, 0U),
              NX_ERROR_BUSY);

    nx_fault_capture_t facts{};
    ASSERT_EQ(nx_fault_record_read(&f103_fault_storage, &facts), NX_SUCCESS);
    EXPECT_EQ(facts.sequence, 17U);
    EXPECT_EQ(facts.domain, NX_FAULT_PLATFORM);
    EXPECT_EQ(facts.reason, 31U);
    EXPECT_EQ(facts.exception, 3U);
    EXPECT_EQ(facts.exception_return, 0xfffffff9U);
    EXPECT_EQ(facts.flags, NX_FAULT_STATUS_VALID);
    EXPECT_EQ(facts.status[0], SCB_CFSR_BFARVALID_Msk);
    EXPECT_EQ(facts.status[1], SCB_HFSR_FORCED_Msk);
    EXPECT_EQ(facts.status[2], 0U);
    EXPECT_EQ(facts.status[3], 0U);
    EXPECT_EQ(facts.status[4], 0U);
    EXPECT_EQ(facts.status[5], f103_fault_scb.BFAR);
    EXPECT_EQ(facts.status[6], SCB_SHCSR_BUSFAULTENA_Msk);
    EXPECT_EQ(facts.status[7], 3U);
    EXPECT_EQ(facts.msp, 0U);
    EXPECT_EQ(facts.psp, 0U);
    EXPECT_EQ(facts.core[6], 0U);
}

TEST_F(F103Fault, RefusesUnavailablePrivilegeAndInvalidStorage) {
    privileged = false;
    EXPECT_EQ(nx_stm32f103rb_fault_capture(&f103_fault_storage, 1U, 2U, 0U),
              NX_ERROR_CONTEXT);
    privileged = true;
    EXPECT_EQ(nx_stm32f103rb_fault_capture(nullptr, 1U, 2U, 0U),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_stm32f103rb_fault_capture(
            reinterpret_cast<nx_fault_record_t*>(0x40000000U), 1U, 2U, 0U),
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_stm32f103rb_fault_capture(
                  reinterpret_cast<nx_fault_record_t*>(
                      reinterpret_cast<uintptr_t>(&f103_fault_storage) + 1U),
                  1U, 2U, 0U),
              NX_ERROR_INVALID);
    nx_fault_capture_t facts{};
    EXPECT_EQ(nx_fault_record_read(&f103_fault_storage, &facts),
              NX_ERROR_EMPTY);
}

TEST_F(F103Fault, DecodesIndependentBootResetAndRejectsCorruption) {
    ASSERT_EQ(nx_stm32f103rb_fault_capture(&f103_fault_storage, 8U, 0U, 0U),
              NX_SUCCESS);
    nx_reset_record_t boot{};
    ASSERT_EQ(nx_reset_record_read(&f103_fault_storage, 0x30U, &boot),
              NX_SUCCESS);
    EXPECT_EQ(boot.reset_causes, 0x30U);
    EXPECT_TRUE(boot.has_fault);
    EXPECT_EQ(boot.fault.sequence, 8U);
    f103_fault_storage.bytes[40] ^= 1U;
    EXPECT_EQ(nx_reset_record_read(&f103_fault_storage, 0x40U, &boot),
              NX_ERROR_IO);
    EXPECT_EQ(boot.reset_causes, 0x30U);
    EXPECT_EQ(boot.fault.sequence, 8U);
}

TEST_F(F103Fault, CapturesOnlyTheBoundedBasicFrameAndSelectedStack) {
    for (uint32_t i = 0U; i < 7U; ++i)
        f103_fault_memory.frame[i] = 0x100U + i;
    constexpr uint32_t xpsr = (1U << 24U) | (1U << 9U);
    f103_fault_memory.frame[7] = xpsr;
    const auto bounds = stack();
    ASSERT_EQ(NX_SUCCESS,
              nx_stm32f103rb_fault_capture_stacked(&f103_fault_storage, 5U, 6U,
                                                   0xfffffffdU, bounds));
    EXPECT_EQ(8U, stack_reads);
    nx_fault_capture_t facts{};
    ASSERT_EQ(NX_SUCCESS, nx_fault_record_read(&f103_fault_storage, &facts));
    EXPECT_EQ(NX_FAULT_STATUS_VALID | NX_FAULT_CORE_VALID |
                  NX_FAULT_STACK_VALID,
              facts.flags);
    EXPECT_EQ(0U, facts.msp);
    EXPECT_EQ(static_cast<uint32_t>(bounds.pointer), facts.psp);
    EXPECT_EQ(static_cast<uint32_t>(bounds.writable_begin), facts.stack_begin);
    EXPECT_EQ(static_cast<uint32_t>(bounds.writable_end), facts.stack_end);
    for (uint32_t i = 0U; i < 7U; ++i)
        EXPECT_EQ(0x100U + i, facts.core[i]);
    EXPECT_EQ(xpsr, facts.core[7]);
    ASSERT_EQ(NX_SUCCESS, nx_fault_record_ack(&f103_fault_storage, 5U));
    f103_fault_memory.frame[7] = (1U << 24U) | 15U;
    ASSERT_EQ(NX_SUCCESS,
              nx_stm32f103rb_fault_capture_stacked(&f103_fault_storage, 6U, 0U,
                                                   0xfffffff1U, bounds));
    ASSERT_EQ(NX_SUCCESS, nx_fault_record_read(&f103_fault_storage, &facts));
    EXPECT_EQ(static_cast<uint32_t>(bounds.pointer), facts.msp);
    EXPECT_EQ(0U, facts.psp);
}

TEST_F(F103Fault, RejectsStackingErrorsAndUnprovedStorageBeforeAnyFrameRead) {
    const auto bounds = stack();
    auto unsafe = bounds;
    unsafe.pointer += 2U;
    auto outside = bounds;
    outside.writable_end = 0x40000000U;
    struct Condition {
        uint32_t exc_return;
        uint32_t cfsr;
        uint32_t hfsr;
        nx_stm32f103rb_fault_stack_t stack;
    };
    const Condition cases[] = {
        {0xffffffe9U, 0U, 0U, bounds},
        {0xfffffff9U, SCB_CFSR_MSTKERR_Msk, 0U, bounds},
        {0xfffffff9U, SCB_CFSR_MUNSTKERR_Msk, 0U, bounds},
        {0xfffffff9U, SCB_CFSR_STKERR_Msk, 0U, bounds},
        {0xfffffff9U, SCB_CFSR_UNSTKERR_Msk, 0U, bounds},
        {0xfffffff9U, 0U, SCB_HFSR_VECTTBL_Msk, bounds},
        {0xfffffff9U, 0U, 0U, unsafe},
        {0xfffffff9U, 0U, 0U, outside},
    };
    f103_fault_memory.frame[7] = 1U << 24U;
    for (const auto& condition : cases) {
        f103_fault_storage = {};
        f103_fault_scb.CFSR = condition.cfsr;
        f103_fault_scb.HFSR = condition.hfsr;
        ASSERT_EQ(NX_SUCCESS, nx_stm32f103rb_fault_capture_stacked(
                                  &f103_fault_storage, 1U, 2U,
                                  condition.exc_return, condition.stack));
        nx_fault_capture_t facts{};
        ASSERT_EQ(NX_SUCCESS,
                  nx_fault_record_read(&f103_fault_storage, &facts));
        EXPECT_EQ(NX_FAULT_STATUS_VALID, facts.flags);
        EXPECT_EQ(condition.exc_return, facts.exception_return);
        EXPECT_EQ(condition.cfsr, facts.status[0]);
        EXPECT_EQ(0U, stack_reads);
    }
}

TEST_F(F103Fault, DoesNotPublishPartialOrAliasedFrameFacts) {
    auto bounds = stack();
    bounds.writable_begin = reinterpret_cast<uintptr_t>(&f103_fault_storage);
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_stm32f103rb_fault_capture_stacked(&f103_fault_storage, 3U, 4U,
                                                   0xfffffff1U, bounds));
    EXPECT_EQ(0U, stack_reads);
    nx_fault_capture_t facts{};
    EXPECT_EQ(NX_ERROR_EMPTY,
              nx_fault_record_read(&f103_fault_storage, &facts));

    bounds = stack();
    bounds.writable_end = bounds.pointer + 8U * sizeof(uint32_t);
    f103_fault_memory.frame[7] = (1U << 24U) | (1U << 9U) | 15U;
    ASSERT_EQ(NX_SUCCESS,
              nx_stm32f103rb_fault_capture_stacked(&f103_fault_storage, 3U, 4U,
                                                   0xfffffff1U, bounds));
    EXPECT_EQ(1U, stack_reads);
    ASSERT_EQ(NX_SUCCESS, nx_fault_record_read(&f103_fault_storage, &facts));
    EXPECT_EQ(NX_FAULT_STATUS_VALID, facts.flags);
    EXPECT_EQ(0U, facts.msp);
    EXPECT_EQ(0U, facts.core[7]);
}
