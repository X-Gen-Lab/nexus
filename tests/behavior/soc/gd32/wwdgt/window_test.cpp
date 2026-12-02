/** \file window_test.cpp
 * \brief GD32 window comparator, irreversible activation and warning IRQ
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "nexus/arch/arch.h"
#include "window.h"
#if defined(GD32F403)
#include "gd32f403_dbg.h"
#include "gd32f403_rcu.h"
#include "gd32f403_wwdgt.h"
#else
#include "gd32f4xx_dbg.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_wwdgt.h"
#endif
#if defined(NX_GD_WWDGT_WARNING)
#include "nexus/soc/gd32_wwdgt_warning.h"
void WWDGT_IRQHandler(void);
#endif
}
#include <gtest/gtest.h>
#include <sys/mman.h>
namespace {
#if defined(GD32F403)
constexpr uint32_t tick = 512U, clk = RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB,
                   debug_mask = DBG_CTL0_WWDGT_HOLD;
#define DBG_CONTROL DBG_CTL0
#else
constexpr uint32_t tick = 256U, clk = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB,
                   debug_mask = DBG_CTL1_WWDGT_HOLD;
#define DBG_CONTROL DBG_CTL1
#endif
bool live, masked, irq_context, hold_gate, hold_enable, gate_after_kick,
    advance_reload, mask_warning;
unsigned reloads, activations, resets;
class Window : public ::testing::Test {
  protected:
    nx_gd_window_t owner{};
    nx_watchdog_port_t face{&nx_gd_window_ops, &owner};
    nx_watchdog_state_t report{};
    void* maps[3]{};
    void SetUp() override {
        uintptr_t addresses[] = {0x40000000, 0xe000e000, 0xe0042000};
        size_t sizes[] = {0x30000, 0x1000, 0x1000};
        for (unsigned i = 0; i < 3; i++) {
            maps[i] =
                mmap(reinterpret_cast<void*>(addresses[i]), sizes[i],
                     PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
            ASSERT_NE(maps[i], MAP_FAILED);
        }
        live = true;
        masked = irq_context = hold_gate = hold_enable = gate_after_kick =
            advance_reload = mask_warning = false;
        reloads = activations = resets = 0;
        RCU_CTL = clk;
        WWDGT_CTL = WWDGT_CFG = 0x7f;
    }
    void TearDown() override {
        size_t sizes[] = {0x30000, 0x1000, 0x1000};
        for (unsigned i = 0; i < 3; i++)
            if (maps[i] && maps[i] != MAP_FAILED)
                munmap(maps[i], sizes[i]);
    }
    nx_result_t prepare() {
#if defined(NX_GD_WWDGT_WARNING)
        return nx_gd_window_prepare_warning(&owner, 3, 5);
#else
        return nx_gd_window_prepare(&owner, 3);
#endif
    }
    void count(uint32_t n) {
        WWDGT_CTL = WWDGT_CTL_WDGTEN | n;
    }
};
} /* namespace */
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return irq_context;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masked;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t prev{static_cast<uint32_t>(masked)};
    masked = true;
    return prev;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t prev) {
    masked = prev.value != 0;
}
extern "C" void nx_arch_dsb(void) {
    if (hold_gate)
        RCU_APB1EN &= ~static_cast<uint32_t>(RCU_APB1EN_WWDGTEN);
    if (mask_warning && (WWDGT_CFG & WWDGT_CFG_EWIE))
        NVIC->ISER[0] = 0;
}
#if defined(GD32F403)
extern "C" bool nx_gd403_system_ready(void) {
    return live;
}
#else
extern "C" bool nx_gd32_system_ready(void) {
    return live;
}
#endif
extern "C" void __real_wwdgt_enable(void);
extern "C" void __wrap_wwdgt_enable(void) {
    ++activations;
    __real_wwdgt_enable();
    if (hold_enable)
        WWDGT_CTL &= ~static_cast<uint32_t>(WWDGT_CTL_WDGTEN);
}
extern "C" void __real_wwdgt_counter_update(uint16_t);
extern "C" void __wrap_wwdgt_counter_update(uint16_t value) {
    uint32_t was = WWDGT_CTL;
    uint32_t before = was & WWDGT_CTL_CNT;
    uint32_t win = WWDGT_CFG & WWDGT_CFG_WIN;
    if ((was & WWDGT_CTL_WDGTEN) && (before > win || before < 64U))
        ++resets;
    __real_wwdgt_counter_update(value);
    WWDGT_CTL |= was & WWDGT_CTL_WDGTEN;
    ++reloads;
    if (advance_reload)
        WWDGT_CTL -= 1U;
    if (gate_after_kick)
        RCU_APB1EN &= ~static_cast<uint32_t>(RCU_APB1EN_WWDGTEN);
}
TEST_F(Window, ColdAdmissionDoesNotEnableOrResetAndRestoresOnlyOwnedGate) {
    RCU_APB1EN = RCU_APB1EN_TIMER2EN;
    DBG_CONTROL = 0x40000000U;
    ASSERT_EQ(prepare(), NX_SUCCESS);
    EXPECT_EQ(WWDGT_CTL, 127U);
    EXPECT_EQ(activations, 0U);
    EXPECT_EQ(nx_watchdog_port_state(&face, &report), NX_SUCCESS);
    EXPECT_FALSE(report.enabled);
    EXPECT_EQ(nx_watchdog_port_enable(&face, 0, false, &report),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER2EN);
    EXPECT_EQ(DBG_CONTROL, 0x40000000U);
}
TEST_F(Window, EqualityLateWarningAndImmediateSecondFeedNeverWriteCounter) {
    ASSERT_EQ(prepare(), NX_SUCCESS);
    ASSERT_EQ(nx_watchdog_port_enable(&face, tick * 10U, true, &report),
              NX_SUCCESS);
    EXPECT_TRUE(report.enabled && report.irreversible && report.debug_freeze);
    EXPECT_TRUE(DBG_CONTROL & debug_mask);
    EXPECT_EQ(WWDGT_CFG & WWDGT_CFG_WIN, 71U);
    EXPECT_EQ(WWDGT_CTL & WWDGT_CTL_CNT, 73U);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_BUSY);
    count(71);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_BUSY);
    count(70);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_SUCCESS);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_BUSY);
    count(64);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    count(63);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(reloads, 1U);
    EXPECT_EQ(resets, 0U);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_ERROR_STATE);
    EXPECT_TRUE(RCU_APB1EN & RCU_APB1EN_WWDGTEN);
}
TEST_F(Window, PrescalerClockAliasAndForeignOwnershipBoundAdmission) {
    live = false;
    EXPECT_EQ(prepare(), NX_ERROR_STATE);
    live = true;
    RCU_CFG0 = RCU_CFG0_APB1PSC;
    EXPECT_EQ(prepare(), NX_ERROR_STATE);
    RCU_CFG0 = 0;
    RCU_APB1EN = RCU_APB1EN_WWDGTEN;
    EXPECT_EQ(prepare(), NX_ERROR_BUSY);
    RCU_APB1EN = 0;
    WWDGT_CTL = 0xe4;
    EXPECT_EQ(prepare(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_ERROR_STATE);
    EXPECT_TRUE(RCU_APB1EN & RCU_APB1EN_WWDGTEN);
    EXPECT_EQ(activations, 0U);
}
TEST_F(Window, UnconfirmedActivationNeverClearsOwnerOrReattempts) {
    ASSERT_EQ(prepare(), NX_SUCCESS);
    hold_enable = true;
    EXPECT_EQ(nx_watchdog_port_enable(&face, tick * 13U, false, &report),
              NX_ERROR_IO);
    EXPECT_TRUE(report.enabled && report.irreversible);
    EXPECT_EQ(nx_watchdog_port_enable(&face, tick * 13U, false, &report),
              NX_ERROR_STATE);
    EXPECT_EQ(activations, 1U);
    EXPECT_EQ(nx_watchdog_port_state(&face, &report), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(report.minimum_timeout_us, 0U);
    EXPECT_EQ(report.maximum_timeout_us, 0U);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_ERROR_STATE);
}
TEST_F(Window, CounterReadbackAllowsOneRealTickAndRejectsGateLoss) {
    ASSERT_EQ(prepare(), NX_SUCCESS);
    ASSERT_EQ(nx_watchdog_port_enable(&face, 64U * tick * 8U, false, &report),
              NX_SUCCESS);
    EXPECT_EQ(WWDGT_CFG & WWDGT_CFG_PSC, 3U << 7U);
    count(90);
    advance_reload = true;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_SUCCESS);
    EXPECT_EQ(WWDGT_CTL & WWDGT_CTL_CNT, 126U);
    count(90);
    gate_after_kick = true;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_IO);
    EXPECT_TRUE(report.irreversible);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_ERROR_STATE);
}
TEST_F(Window, FailedColdGateAndUnsupportedTimingsRemainReversible) {
    hold_gate = true;
    EXPECT_EQ(prepare(), NX_ERROR_IO);
    EXPECT_EQ(activations, 0U);
    hold_gate = false;
    EXPECT_EQ(nx_gd_window_close(&owner), NX_SUCCESS);
    ASSERT_EQ(prepare(), NX_SUCCESS);
    EXPECT_EQ(nx_watchdog_port_enable(&face, tick * 4U, false, &report),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_watchdog_port_enable(&face, 64U * tick * 8U + 1U, false, &report),
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_SUCCESS);
}
#if defined(NX_GD_WWDGT_WARNING)
TEST_F(Window, LostWarningLinePreservesTheReceiptAndInhibitsFeed) {
    ASSERT_EQ(prepare(), NX_SUCCESS);
    ASSERT_EQ(nx_watchdog_port_enable(&face, 20U * tick, false, &report),
              NX_SUCCESS);
    count(70);
    NVIC->ISER[0] = 0;
    bool seen = true;
    EXPECT_EQ(nx_gd32_wwdgt_warning_take(&face, &seen), NX_ERROR_STATE);
    EXPECT_TRUE(seen);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(reloads, 0U);
}
TEST_F(Window, RealIrqClearsOnlyEwifAndNeverFeedsBeforeReset) {
    ASSERT_EQ(prepare(), NX_SUCCESS);
    bool seen = true;
    EXPECT_EQ(nx_gd32_wwdgt_warning_take(&face, &seen), NX_ERROR_STATE);
    ASSERT_EQ(nx_watchdog_port_enable(&face, 20U * tick, false, &report),
              NX_SUCCESS);
    EXPECT_NE(WWDGT_CFG & WWDGT_CFG_EWIE, 0U);
    EXPECT_NE(NVIC_GetEnableIRQ(WWDGT_IRQn), 0U);
    EXPECT_EQ(NVIC_GetPriority(WWDGT_IRQn), 5U);
    count(64);
    WWDGT_STAT = WWDGT_STAT_EWIF;
    irq_context = true;
    WWDGT_IRQHandler();
    irq_context = false;
    EXPECT_EQ(WWDGT_STAT, 0U);
    EXPECT_EQ(WWDGT_CTL & WWDGT_CTL_CNT, 64U);
    EXPECT_EQ(reloads, 0U);
    ASSERT_EQ(nx_gd32_wwdgt_warning_take(&face, &seen), NX_SUCCESS);
    EXPECT_TRUE(seen);
    ASSERT_EQ(nx_gd32_wwdgt_warning_take(&face, &seen), NX_SUCCESS);
    EXPECT_FALSE(seen);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_ERROR_STATE);
}
TEST_F(Window, IrqFailureAfterStickyWarningRetainsWatchdogAndNeverFeeds) {
    ASSERT_EQ(prepare(), NX_SUCCESS);
    mask_warning = true;
    EXPECT_EQ(nx_watchdog_port_enable(&face, 12U * tick, false, &report),
              NX_ERROR_IO);
    EXPECT_TRUE(report.irreversible);
    EXPECT_NE(WWDGT_CFG & WWDGT_CFG_EWIE, 0U);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd_window_close(&owner), NX_ERROR_STATE);
}
#endif
