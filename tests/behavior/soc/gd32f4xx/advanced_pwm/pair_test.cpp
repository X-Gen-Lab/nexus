/**
 * \file pair_test.cpp
 * \brief TIMER0 asynchronous break, duty shadow and recoverable release.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/advanced_pwm/advanced_pwm.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
}
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
bool enabled, active, pending, was_reset;
uint32_t priority, irq_mask;
enum class Fault {
    None,
    PulseOnEnable,
    HoldPOEN,
    KeepPriority,
    KeepReset,
    Gate,
    KeepBRK
};
Fault fault;
constexpr uint32_t pair = TIMER_CHCTL2_CH0EN | TIMER_CHCTL2_CH0NEN;
void hw_break() {
    TIMER_INTF(TIMER0) |= TIMER_INTF_BRKIF;
    TIMER_CCHP(TIMER0) &= ~TIMER_CCHP_POEN;
    pending = enabled && (TIMER_DMAINTEN(TIMER0) & TIMER_DMAINTEN_BRKIE);
}
class Pair : public testing::Test {
  protected:
    nx_gd_pair_t p{};
    nx_gd_pair_config_t cfg{800, 1000000, 252, 5, false, false, true};
    void* mmio{MAP_FAILED};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                    PROT_READ | PROT_WRITE,
                    MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        enabled = active = pending = was_reset = false;
        priority = 11;
        irq_mask = 0;
        fault = Fault::None;
        RCU_AHB1EN = RCU_AHB1EN_PAEN;
        GPIO_ISTAT(GPIOA) = GPIO_PIN_6;
    }
    void TearDown() override {
        if (mmio == MAP_FAILED)
            return;
        fault = Fault::None;
        active = false;
        RCU_APB2RST = 0U;
        TIMER_DMAINTEN(TIMER8) = 0U;
        EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
        munmap(mmio, 0x30000U);
    }
    void open() {
        ASSERT_EQ(nx_gd_pair_prepare(&p, &cfg), NX_SUCCESS);
    }
};
TEST_F(Pair,
       ExactlyEncodedDeadtimeUsesTimerClockAndStagedDutyIncludesEndpoints) {
    open();
    nx_advanced_pwm_state_t st{};
    ASSERT_EQ(nx_gd_pair_ops.state(&p, &st), NX_SUCCESS);
    EXPECT_EQ(st.tick_hz, 1000000U);
    EXPECT_EQ(st.deadtime_hz, 16000000U);
    EXPECT_EQ(TIMER_CCHP(TIMER0) & 255U, 190U);
    EXPECT_EQ(TIMER_PSC(TIMER0), 15U);
    EXPECT_EQ(TIMER_CCHP(TIMER0) &
                  (TIMER_CCHP_OAEN | TIMER_CCHP_PROT | TIMER_CCHP_POEN),
              0U);
    ASSERT_EQ(nx_gd_pair_ops.set_duty(&p, 800), NX_SUCCESS);
    EXPECT_EQ(nx_gd_pair_ops.set_duty(&p, 801), NX_ERROR_INVALID);
    EXPECT_EQ(TIMER_CH0CV(TIMER0), 800U);
    ASSERT_EQ(nx_gd_pair_ops.start(&p), NX_SUCCESS);
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), pair);
    ASSERT_EQ(nx_gd_pair_ops.set_duty(&p, 0), NX_SUCCESS);
    ASSERT_EQ(nx_gd_pair_ops.stop(&p), NX_SUCCESS);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & (GPIO_PIN_7 | GPIO_PIN_8), GPIO_PIN_7);
    EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
    EXPECT_FALSE(enabled);
    EXPECT_EQ(priority, 11U);
}
TEST_F(Pair, DeadtimeEncodingBoundariesAndUnrepresentableValues) {
    for (const uint32_t ticks :
         {0U, 127U, 128U, 254U, 256U, 504U, 512U, 1008U}) {
        cfg.deadtime_ticks = ticks;
        open();
        EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
    }
    for (const uint32_t ticks : {129U, 255U, 257U, 511U, 1009U}) {
        cfg.deadtime_ticks = ticks;
        EXPECT_EQ(nx_gd_pair_prepare(&p, &cfg), NX_ERROR_INVALID);
        EXPECT_EQ(RCU_APB2EN & RCU_APB2EN_TIMER0EN, 0U);
    }
}
TEST_F(Pair, AsynchronousBreakAlreadyRemovesOutputsBeforeIsrAndStaysLatched) {
    open();
    ASSERT_EQ(nx_gd_pair_ops.start(&p), NX_SUCCESS);
    hw_break();
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    nx_gd_pair_irq(&p);
    EXPECT_TRUE(p.fault);
    EXPECT_EQ(TIMER_DMAINTEN(TIMER0) & TIMER_DMAINTEN_BRKIE, 0U);
    ASSERT_EQ(nx_gd_pair_ops.stop(&p), NX_SUCCESS);
    EXPECT_NE(TIMER_INTF(TIMER0) & TIMER_INTF_BRKIF, 0U);
    EXPECT_NE(nx_gd_pair_ops.start(&p), NX_SUCCESS);
    GPIO_ISTAT(GPIOA) = 0U;
    EXPECT_EQ(nx_gd_pair_ops.clear_fault(&p), NX_ERROR_BUSY);
    GPIO_ISTAT(GPIOA) = GPIO_PIN_6;
    ASSERT_EQ(nx_gd_pair_ops.clear_fault(&p), NX_SUCCESS);
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), 0U);
    ASSERT_EQ(nx_gd_pair_ops.start(&p), NX_SUCCESS);
}
TEST_F(Pair,
       PulseDuringEnableWhilePinHasAlreadyRecoveredIsNeverReportedAsStart) {
    open();
    fault = Fault::PulseOnEnable;
    EXPECT_NE(nx_gd_pair_ops.start(&p), NX_SUCCESS);
    EXPECT_TRUE(p.fault);
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), 0U);
}
TEST_F(Pair, ActiveHighBreakAndFailedAcknowledgeRequireNewExplicitRecovery) {
    GPIO_ISTAT(GPIOA) = GPIO_PIN_6;
    cfg.active_high = true;
    open();
    EXPECT_TRUE(p.fault);
    EXPECT_NE(TIMER_CCHP(TIMER0) & TIMER_CCHP_BRKP, 0U);
    GPIO_ISTAT(GPIOA) = 0U;
    hw_break();
    fault = Fault::KeepBRK;
    EXPECT_EQ(nx_gd_pair_ops.clear_fault(&p), NX_ERROR_IO);
    EXPECT_TRUE(p.fault);
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    fault = Fault::None;
    EXPECT_EQ(nx_gd_pair_ops.clear_fault(&p), NX_SUCCESS);
}
TEST_F(Pair, SharedTimer8InterruptNeverAcknowledgedOrDisabled) {
    RCU_APB2EN = RCU_APB2EN_TIMER8EN;
    TIMER_DMAINTEN(TIMER8) = TIMER_DMAINTEN_UPIE;
    TIMER_INTF(TIMER8) = TIMER_INTF_UPIF;
    EXPECT_EQ(nx_gd_pair_prepare(&p, &cfg), NX_ERROR_BUSY);
    TIMER_DMAINTEN(TIMER8) = 0U;
    open();
    TIMER_DMAINTEN(TIMER8) = TIMER_DMAINTEN_UPIE;
    nx_gd_pair_irq(&p);
    EXPECT_FALSE(p.fault);
    EXPECT_EQ(nx_gd_pair_close(&p), NX_ERROR_BUSY);
    EXPECT_TRUE(enabled);
    EXPECT_EQ(TIMER_INTF(TIMER8), TIMER_INTF_UPIF);
    TIMER_DMAINTEN(TIMER8) = 0U;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_TIMER8EN);
}
TEST_F(Pair,
       PendingInterruptLockedMuxAndExistingTimerAreRejectedWithoutWrites) {
    pending = true;
    EXPECT_EQ(nx_gd_pair_prepare(&p, &cfg), NX_ERROR_BUSY);
    pending = false;
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_6;
    EXPECT_EQ(nx_gd_pair_prepare(&p, &cfg), NX_ERROR_BUSY);
    GPIO_LOCK(GPIOA) = 0U;
    TIMER_CCHP(TIMER0) = TIMER_CCHP_OAEN;
    EXPECT_EQ(nx_gd_pair_prepare(&p, &cfg), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
    EXPECT_EQ(TIMER_CCHP(TIMER0), TIMER_CCHP_OAEN);
    EXPECT_FALSE(enabled);
}
TEST_F(Pair, FailedOutputDetachPriorityResetAndGateKeepOwnershipForRetry) {
    open();
    ASSERT_EQ(nx_gd_pair_ops.start(&p), NX_SUCCESS);
    fault = Fault::HoldPOEN;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_ERROR_IO);
    EXPECT_TRUE(p.vector);
    fault = Fault::KeepPriority;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_ERROR_IO);
    EXPECT_TRUE(p.vector);
    fault = Fault::KeepReset;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_ERROR_IO);
    EXPECT_TRUE(p.timer);
    fault = Fault::Gate;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_ERROR_IO);
    EXPECT_TRUE(p.gate);
    fault = Fault::None;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
}
TEST_F(Pair, ForeignResetAndLatePadMuxAreRetainedUntilOwnerCanRetry) {
    open();
    RCU_APB2RST |= RCU_APB2RST_TIMER0RST;
    EXPECT_NE(nx_gd_pair_close(&p), NX_SUCCESS);
    EXPECT_NE(RCU_APB2RST & RCU_APB2RST_TIMER0RST, 0U);
    RCU_APB2RST = 0U;
    GPIO_AFSEL1(GPIOA) = 3U;
    EXPECT_NE(nx_gd_pair_close(&p), NX_SUCCESS);
    EXPECT_EQ(GPIO_AFSEL1(GPIOA) & 15U, 3U);
    GPIO_AFSEL1(GPIOA) = 1U;
    EXPECT_EQ(nx_gd_pair_close(&p), NX_SUCCESS);
}
} /* namespace */
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return irq_mask != 0U;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{irq_mask};
    irq_mask = 1U;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t old) {
    irq_mask = old.value;
}
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" void nx_arch_dsb(void) {
    if (fault == Fault::PulseOnEnable &&
        (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN)) {
        hw_break();
        fault = Fault::None;
    }
    if (fault == Fault::HoldPOEN)
        TIMER_CCHP(TIMER0) |= TIMER_CCHP_POEN;
    if (RCU_APB2RST & RCU_APB2RST_TIMER0RST)
        was_reset = true;
    if (fault == Fault::KeepReset && was_reset)
        RCU_APB2RST |= RCU_APB2RST_TIMER0RST;
    if (fault == Fault::Gate)
        RCU_APB2EN |= RCU_APB2EN_TIMER0EN;
    if (RCU_APB2RST & RCU_APB2RST_TIMER0RST)
        std::memset(reinterpret_cast<void*>(TIMER0), 0, 0x60);
}
extern "C" void nx_gd_pair_model_ack(uint32_t f) {
    if (fault != Fault::KeepBRK)
        TIMER_INTF(TIMER0) &= ~f;
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type) {
    return enabled;
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type) {
    return pending;
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type) {
    return active;
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type) {
    return priority;
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type) {
    enabled = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type) {
    enabled = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type) {
    pending = false;
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type, uint32_t n) {
    if (fault != Fault::KeepPriority)
        priority = n;
}
