/**
 * \file            exti_test.cpp
 * \brief           External GPIO lines, shared vectors, loss and join failures
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/exti/exti.h"
#include "gd32f4xx_exti.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_syscfg.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
bool enabled[91], pending[91], active[91];
uint32_t priority[91], irq_mask, acknowledgements;
nx_time_us_t now;
enum class Fault { None, Disable, Ack, Gate, Priority, Enable };
Fault fault;
constexpr uint32_t first = 1U << 6U, second = 1U << 9U, foreign = 1U << 8U;
class Exti : public testing::Test {
  protected:
    void* mmio{MAP_FAILED};
    nx_gd_exti_state_t a{}, b{};
    nx_exti_event_t data_a[2]{}, data_b[2]{};
    nx_gd_exti_config_t ca{GPIOB, data_a, 2, NX_EXTI_BOTH, 1, 6, 5, 1};
    nx_gd_exti_config_t cb{GPIOC, data_b, 2, NX_EXTI_FALLING, 2, 9, 5, 0};
    nx_gd_exti_state_t* ports[2]{&a, &b};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        for (unsigned i = 0; i < 91U; ++i) {
            enabled[i] = false;
            pending[i] = false;
            active[i] = false;
            priority[i] = 12U;
        }
        irq_mask = 0U;
        acknowledgements = 0;
        now = 10;
        fault = Fault::None;
        RCU_AHB1EN = RCU_AHB1EN_PBEN | RCU_AHB1EN_PCEN;
    }
    void TearDown() override {
        fault = Fault::None;
        if (mmio != MAP_FAILED) {
            EXTI_INTEN &= ~foreign;
            EXTI_PD &= ~foreign;
            active[EXTI5_9_IRQn] = false;
            EXPECT_EQ(nx_gd_exti_close(&b), NX_SUCCESS);
            EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
            munmap(mmio, 0x30000U);
        }
    }
    void deliver(uint32_t bits) {
        EXTI_PD |= bits;
        nx_gd_exti_dispatch(ports, 2, first | second);
    }
};

TEST_F(Exti, ConfiguresOnlySelectedMuxPadAndRetainsBorrowedSyscfgGate) {
    const uint32_t saved_mux = 0xabcd4321U, saved_mode = 0xe0034567U,
                   saved_pull = 0x76004321U;
    SYSCFG_EXTISS1 = saved_mux;
    GPIO_CTL(GPIOB) = saved_mode;
    GPIO_PUD(GPIOB) = saved_pull;
    RCU_APB2EN |= RCU_APB2EN_SYSCFGEN;
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    EXPECT_EQ((SYSCFG_EXTISS1 >> 8U) & 15U, 1U);
    EXPECT_EQ(GPIO_CTL(GPIOB) & (3U << 12U), 0U);
    EXPECT_EQ(GPIO_PUD(GPIOB) & (3U << 12U), 1U << 12U);
    EXPECT_EQ(EXTI_RTEN, first);
    EXPECT_EQ(EXTI_FTEN, first);
    GPIO_ISTAT(GPIOB) = first;
    bool high = false;
    EXPECT_EQ(nx_gd_exti_ops.level(&a, &high), NX_SUCCESS);
    EXPECT_TRUE(high);
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_EQ(SYSCFG_EXTISS1, saved_mux);
    EXPECT_EQ(GPIO_CTL(GPIOB), saved_mode);
    EXPECT_EQ(GPIO_PUD(GPIOB), saved_pull);
    EXPECT_NE(RCU_APB2EN & RCU_APB2EN_SYSCFGEN, 0U);
    EXPECT_EQ(priority[EXTI5_9_IRQn], 12U);
}
TEST_F(Exti, SharedLinesKeepPriorityAndDrainOnlyTheirOwnSources) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    ASSERT_EQ(nx_gd_exti_prepare(&b, &cb), NX_SUCCESS);
    GPIO_ISTAT(GPIOB) = first;
    deliver(first | second | foreign);
    EXPECT_EQ(EXTI_PD, foreign);
    nx_exti_event_t e{};
    size_t n = 0;
    ASSERT_EQ(nx_gd_exti_ops.read(&a, &e, 1, &n), NX_SUCCESS);
    EXPECT_EQ(e.edge, NX_EXTI_RISING);
    EXPECT_NE(e.flags & NX_EXTI_EVENT_COALESCED, 0U);
    ASSERT_EQ(nx_gd_exti_ops.stop(&a), NX_SUCCESS);
    EXPECT_TRUE(enabled[EXTI5_9_IRQn]);
    EXPECT_EQ(priority[EXTI5_9_IRQn], 5U);
    ASSERT_EQ(nx_gd_exti_ops.read(&b, &e, 1, &n), NX_SUCCESS);
    EXPECT_EQ(e.edge, NX_EXTI_FALLING);
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_NE(RCU_APB2EN & RCU_APB2EN_SYSCFGEN, 0U);
    EXPECT_EQ(nx_gd_exti_close(&b), NX_SUCCESS);
    EXPECT_FALSE(enabled[EXTI5_9_IRQn]);
    EXPECT_EQ(RCU_APB2EN & RCU_APB2EN_SYSCFGEN, 0U);
}
TEST_F(Exti, LateInterruptForUnstartedOrAlreadyStoppedPublisherIsPreserved) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    EXTI_INTEN |= second;
    deliver(first | second);
    EXPECT_EQ(EXTI_PD, second);
    EXPECT_EQ(acknowledgements, first);
    EXTI_INTEN &= ~second;
}
TEST_F(Exti, LossFollowsOlderFactsAndLevelDoesNotConsumePending) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    for (unsigned i = 0; i < 4; ++i)
        deliver(first);
    EXTI_PD |= first;
    GPIO_ISTAT(GPIOB) = first;
    bool sample = false;
    EXPECT_EQ(nx_gd_exti_ops.level(&a, &sample), NX_SUCCESS);
    EXPECT_TRUE(sample);
    EXPECT_NE(EXTI_PD & first, 0U);
    nx_exti_event_t events[3]{};
    size_t n = 0;
    ASSERT_EQ(nx_gd_exti_ops.read(&a, events, 3, &n), NX_SUCCESS);
    ASSERT_EQ(n, 3U);
    EXPECT_EQ(events[0].flags, NX_EXTI_EVENT_COALESCED);
    EXPECT_EQ(events[1].flags, NX_EXTI_EVENT_COALESCED);
    EXPECT_EQ(events[2].flags, NX_EXTI_EVENT_LOSS);
    EXPECT_EQ(nx_gd_exti_ops.read(&a, events, 3, &n), NX_ERROR_EMPTY);
}
TEST_F(Exti, AClockOrMuxLossPublishesALossBoundaryInsteadOfAPadEdge) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    GPIO_ISTAT(GPIOB) = first;
    deliver(first);
    RCU_AHB1EN &= ~(uint32_t)RCU_AHB1EN_PBEN;
    deliver(first);
    bool sample = false;
    EXPECT_EQ(nx_gd_exti_ops.level(&a, &sample), NX_ERROR_IO);
    EXPECT_FALSE(sample);
    RCU_AHB1EN |= RCU_AHB1EN_PBEN;
    nx_exti_event_t events[2]{};
    size_t n = 0U;
    ASSERT_EQ(nx_gd_exti_ops.read(&a, events, 2U, &n), NX_SUCCESS);
    ASSERT_EQ(n, 2U);
    EXPECT_EQ(events[0].flags, NX_EXTI_EVENT_COALESCED);
    EXPECT_EQ(events[1].flags, NX_EXTI_EVENT_LOSS);
    SYSCFG_EXTISS1 ^= 1U << 8U;
    EXPECT_EQ(nx_gd_exti_ops.level(&a, &sample), NX_ERROR_IO);
    deliver(first);
    ASSERT_EQ(nx_gd_exti_ops.read(&a, events, 2U, &n), NX_SUCCESS);
    ASSERT_EQ(n, 1U);
    EXPECT_EQ(events[0].flags, NX_EXTI_EVENT_LOSS);
}
TEST_F(Exti, RefusesForeignLineVectorResetAndLockedPadBeforeEffects) {
    EXTI_FTEN = first;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXTI_FTEN = 0;
    EXTI_PD = first;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXTI_PD = 0;
    EXTI_INTEN = foreign;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXTI_INTEN = 0;
    enabled[EXTI5_9_IRQn] = true;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    enabled[EXTI5_9_IRQn] = false;
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | first;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    GPIO_LOCK(GPIOB) = 0;
    RCU_APB2RST = RCU_APB2RST_SYSCFGRST;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB2EN, 0U);
    EXPECT_EQ(SYSCFG_EXTISS1, 0U);
}
TEST_F(Exti, ANewForeignRouteIsPreservedDuringWithdrawalAndRetry) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    SYSCFG_EXTISS1 = 3U << 8U;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_BUSY);
    EXPECT_FALSE(a.live);
    EXPECT_NE(a.config, nullptr);
    EXPECT_EQ(SYSCFG_EXTISS1, 3U << 8U);
    EXPECT_NE(RCU_APB2EN & RCU_APB2EN_SYSCFGEN, 0U);
    SYSCFG_EXTISS1 = 1U << 8U;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
}
TEST_F(Exti, ClosingSourceReadsBackEveryAckAndRestoresPriorityOnRetry) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    EXTI_PD |= first;
    fault = Fault::Ack;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_IO);
    EXPECT_NE(RCU_APB2EN & RCU_APB2EN_SYSCFGEN, 0U);
    fault = Fault::Disable;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_IO);
    fault = Fault::Priority;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_IO);
    fault = Fault::None;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_EQ(priority[EXTI5_9_IRQn], 12U);
}
TEST_F(Exti, FailedVectorEnableAndGateReleaseKeepRetryReceipts) {
    fault = Fault::Enable;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_IO);
    fault = Fault::Gate;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_IO);
    EXPECT_NE(a.config, nullptr);
    fault = Fault::None;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_EQ(EXTI_INTEN, 0U);
    EXPECT_FALSE(enabled[EXTI5_9_IRQn]);
}
} /* namespace */
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return irq_mask != 0;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{irq_mask};
    irq_mask = 1;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t old) {
    irq_mask = old.value;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now++;
}
extern "C" void nx_arch_dsb(void) {
    if (fault == Fault::Gate)
        RCU_APB2EN |= RCU_APB2EN_SYSCFGEN;
}
extern "C" void nx_gd32_model_exti_ack(uint32_t bits) {
    acknowledgements = bits;
    if (fault != Fault::Ack)
        EXTI_PD &= ~bits;
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type irq) {
    return enabled[irq];
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type irq) {
    return pending[irq];
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type irq) {
    return active[irq];
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type irq) {
    return priority[irq];
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type irq) {
    if (fault != Fault::Enable)
        enabled[irq] = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type irq) {
    if (fault != Fault::Disable)
        enabled[irq] = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type irq) {
    pending[irq] = false;
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type irq, uint32_t n) {
    if (fault != Fault::Priority)
        priority[irq] = n;
}
