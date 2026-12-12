/**
 * \file            sleep_test.cpp
 * \brief           F470 shallow sleep with the real ClockDomain and ARM WFI
 * guard \author          Nexus Team

 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"
#include "nexus/components/clock_domain_owner.h"
#include "nexus/soc/gd32f470_sleep.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
uint32_t mask, control, waits;
bool live;
uint32_t* publish_on_mask;
class Gd32ShallowSleep : public testing::Test {
  protected:
    nx_clock_domain_t domain{};
    nx_clock_lease_t lease{};
    nx_clock_barrier_t barrier{};
    uint32_t sequence{11U};
    bool slept{true};
    void* memory{MAP_FAILED};
    void SetUp() override {
        memory = mmap(reinterpret_cast<void*>(RCU_BASE & ~0xfffU), 4096U,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        ASSERT_NE(memory, MAP_FAILED);
        mask = control = waits = 0U;
        live = true;
        publish_on_mask = nullptr;
        RCU_APB1SPEN = RCU_APB1SPEN_TIMER1SPEN;
        ASSERT_EQ(nx_clock_domain_construct(&domain, 1U), NX_SUCCESS);
    }
    void TearDown() override {
        if (memory != MAP_FAILED)
            munmap(memory, 4096U);
    }
    nx_result_t enter() {
        return nx_gd32f470_sleep(barrier, &sequence, 11U, &slept);
    }
};
TEST_F(Gd32ShallowSleep, PreservesTimerDomainAndMasksAcrossActualGuardedWait) {
    ASSERT_EQ(nx_clock_domain_close(&domain, &barrier), NX_SUCCESS);
    const uint64_t epoch = domain.epoch;
    ASSERT_EQ(enter(), NX_SUCCESS);
    EXPECT_TRUE(slept);
    EXPECT_EQ(waits, 1U);
    EXPECT_EQ(mask, 0U);
    EXPECT_EQ(RCU_APB1SPEN, RCU_APB1SPEN_TIMER1SPEN);
    EXPECT_EQ(domain.epoch, epoch);
}
TEST_F(Gd32ShallowSleep, RefusesGatedTimerOrLostSystemReadback) {
    ASSERT_EQ(nx_clock_domain_close(&domain, &barrier), NX_SUCCESS);
    RCU_APB1SPEN = 0U;
    EXPECT_EQ(enter(), NX_ERROR_UNSUPPORTED);
    EXPECT_FALSE(slept);
    RCU_APB1SPEN = RCU_APB1SPEN_TIMER1SPEN;
    live = false;
    EXPECT_EQ(enter(), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(waits, 0U);
}
TEST_F(Gd32ShallowSleep, BorrowMustSettleAndWakePublishedAtFinalMaskSkipsWfi) {
    ASSERT_EQ(nx_clock_domain_acquire(&domain, &lease), NX_SUCCESS);
    ASSERT_EQ(nx_clock_domain_close(&domain, &barrier), NX_SUCCESS);
    EXPECT_EQ(enter(), NX_ERROR_BUSY);
    EXPECT_EQ(waits, 0U);
    ASSERT_EQ(nx_clock_domain_release(&domain, &lease), NX_SUCCESS);
    publish_on_mask = &sequence;
    EXPECT_EQ(enter(), NX_SUCCESS);
    EXPECT_FALSE(slept);
    EXPECT_EQ(waits, 0U);
}
TEST_F(Gd32ShallowSleep, RejectsStaleBarrierDeepScrAndAlreadyMaskedCaller) {
    ASSERT_EQ(nx_clock_domain_close(&domain, &barrier), NX_SUCCESS);
    control = SCB_SCR_SLEEPDEEP_Msk;
    EXPECT_EQ(enter(), NX_ERROR_UNSUPPORTED);
    mask = 1U;
    EXPECT_EQ(enter(), NX_ERROR_CONTEXT);
    EXPECT_EQ(mask, 1U);
    mask = control = 0U;
    ASSERT_EQ(nx_clock_domain_reopen(barrier), NX_SUCCESS);
    EXPECT_EQ(enter(), NX_ERROR_STATE);
    EXPECT_EQ(waits, 0U);
}
} /* namespace */

extern "C" bool nx_gd32_system_ready(void) {
    return live;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" uint32_t nx_arch_exception_number(void) {
    return 0U;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" nx_arch_irq_masks_t nx_arch_irq_masks(void) {
    return {mask, 0U, 0U};
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t saved{mask};
    mask = 1U;
    if (publish_on_mask) {
        ++*publish_on_mask;
        publish_on_mask = nullptr;
    }
    return saved;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t state) {
    mask = state.value;
}
extern "C" uint32_t nx_arch_sleep_model_control(void) {
    return control;
}
extern "C" void nx_arch_sleep_model_wfi(void) {
    EXPECT_EQ(mask, 1U);
    ++waits;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" void nx_arch_isb(void) {
}
