/**
 * \file            watchdog_test.cpp
 * \brief           GD470 official nominal formula and retained setup contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-16
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_dbg.h"
#include "gd32f4xx_fmc.h"
#include "gd32f4xx_fwdgt.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#include "watchdog.h"
}
#include <cstdlib>
#include <cstring>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace {
uint32_t watchdog_registers[4];
uint32_t rcu_registers[64];
uint32_t flash_registers[16];
uint32_t debug_registers[4];
uint32_t timer_registers[32];
unsigned capture_edges;
bool refuse_capture_clear;
bool refuse_remap;
nx_gd32_watchdog_state_t port;
bool hold_lsi;
bool refuse_lsi_release;
bool refuse_debug;
bool hold_update;
bool privileged;
bool in_isr;
bool irq_masked;
bool enabled;
uint32_t feeds;
testing::MockFunction<void(volatile uint32_t*, uint32_t)>* writes;
volatile uint32_t* last_register;
} /* namespace */

extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}
extern "C" bool nx_arch_in_isr(void) {
    return in_isr;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return irq_masked;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    const nx_arch_irq_state_t previous{irq_masked ? 1U : 0U};
    irq_masked = true;
    return previous;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t previous) {
    irq_masked = previous.value != 0U;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" void nx_arch_isb(void) {
}
extern "C" volatile uint32_t* nx_gd32_test_watchdog_address(uint32_t address) {
    if (last_register == &watchdog_registers[0]) {
        if (watchdog_registers[0] == FWDGT_KEY_ENABLE)
            enabled = true;
        if (watchdog_registers[0] == FWDGT_KEY_RELOAD)
            ++feeds;
        watchdog_registers[0] = 0U;
    }
    if (hold_update && (last_register == &watchdog_registers[1] ||
                        last_register == &watchdog_registers[2]))
        watchdog_registers[3] = FWDGT_STAT_PUD | FWDGT_STAT_RUD;
    last_register = nullptr;
    if (address >= FWDGT && address < FWDGT + sizeof(watchdog_registers)) {
        last_register = &watchdog_registers[(address - FWDGT) / 4U];
        return last_register;
    }
    if (address >= RCU_BASE && address < RCU_BASE + sizeof(rcu_registers)) {
        return &rcu_registers[(address - RCU_BASE) / 4U];
    }
    if (address >= FMC_BASE && address < FMC_BASE + sizeof(flash_registers)) {
        return &flash_registers[(address - FMC_BASE) / 4U];
    }
    if (address >= DBG_BASE && address < DBG_BASE + sizeof(debug_registers)) {
        return &debug_registers[(address - DBG_BASE) / 4U];
    }
    if (address >= TIMER4 && address < TIMER4 + sizeof(timer_registers)) {
        return &timer_registers[(address - TIMER4) / 4U];
    }
    std::abort();
}
extern "C" void nx_gd32_test_watchdog_write(volatile uint32_t* address,
                                            uint32_t value) {
    if (writes != nullptr) {
        writes->Call(address, value);
    }
    if (address == &DBG_CTL1 && refuse_debug) {
        return;
    }
    if (address == &RCU_RSTSCK) {
        if (refuse_lsi_release && (value & RCU_RSTSCK_IRC32KEN) == 0U) {
            return;
        }
        if ((value & RCU_RSTSCK_IRC32KEN) != 0U && !hold_lsi) {
            value |= RCU_RSTSCK_IRC32KSTB;
        } else {
            value &= ~RCU_RSTSCK_IRC32KSTB;
        }
    }
    if (address == &timer_registers[0x20U / 4U] &&
        (value & TIMER_CHCTL2_CH3EN) == 0U) {
        if (refuse_capture_clear)
            return;
        capture_edges = 0U;
    }
    if (refuse_remap && address == &TIMER_IRMP(TIMER4) && value != 0U)
        return;
    if (address == &TIMER_INTF(TIMER4)) {
        *address &= value;
        return;
    }
    *address = value;
    if (hold_update && (address == &FWDGT_PSC || address == &FWDGT_RLD)) {
        FWDGT_STAT = FWDGT_STAT_PUD | FWDGT_STAT_RUD;
    }
    if (address == &FWDGT_CTL && value == FWDGT_KEY_ENABLE) {
        enabled = true;
    }
    if (address == &FWDGT_CTL && value == FWDGT_KEY_RELOAD) {
        ++feeds;
    }
}
extern "C" void nx_gd32_test_watchdog_poll(void* context) {
    (void)context;
    if (!hold_lsi && (RCU_RSTSCK & RCU_RSTSCK_IRC32KEN) != 0U) {
        RCU_RSTSCK |= RCU_RSTSCK_IRC32KSTB;
    }
}
class Gd470Watchdog : public testing::Test {
  protected:
    nx_watchdog_state_t observed{};
    void SetUp() override {
        std::memset(watchdog_registers, 0, sizeof(watchdog_registers));
        std::memset(rcu_registers, 0, sizeof(rcu_registers));
        std::memset(flash_registers, 0, sizeof(flash_registers));
        std::memset(debug_registers, 0, sizeof(debug_registers));
        std::memset(timer_registers, 0, sizeof(timer_registers));
        capture_edges = 0U;
        refuse_capture_clear = false;
        refuse_remap = false;
        port = {};
        FMC_OBCTL0 = FMC_OBCTL0_NWDG_HW;
        hold_lsi = false;
        refuse_lsi_release = false;
        refuse_debug = false;
        hold_update = false;
        privileged = true;
        in_isr = false;
        irq_masked = false;
        enabled = false;
        feeds = 0U;
        writes = nullptr;
        last_register = nullptr;
        ASSERT_EQ(NX_SUCCESS, nx_gd32_watchdog_initialize(&port));
    }
    void TearDown() override {
        writes = nullptr;
        refuse_lsi_release = false;
        refuse_debug = false;
        hold_update = false;
        FWDGT_STAT = 0U;
        privileged = true;
        in_isr = false;
        irq_masked = false;
        /* A new modeled power-on resets private retained storage and options.
         * This is fixture isolation, never a hardware disable operation. */
        port.state.enabled = false;
        FMC_OBCTL0 = FMC_OBCTL0_NWDG_HW;
        (void)nx_gd32_watchdog_stop(&port);
    }
};

TEST_F(Gd470Watchdog, OneSecondUsesReloadTimesDividerPlusOne) {
    RCU_RSTSCK = RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_IRC32KSTB;
    ASSERT_EQ(NX_SUCCESS,
              nx_gd32_watchdog_enable(&port, 1000000U, true, &observed));
    EXPECT_EQ(1U, FWDGT_PSC);
    EXPECT_EQ(4000U, FWDGT_RLD);
    EXPECT_TRUE(observed.enabled);
    EXPECT_TRUE(observed.irreversible);
    EXPECT_EQ(0U, observed.minimum_timeout_us);
    EXPECT_EQ(0U, observed.maximum_timeout_us);
    EXPECT_TRUE(observed.debug_freeze);
}
TEST_F(Gd470Watchdog, MaximumNominalRequestUsesExactLastReload) {
    RCU_RSTSCK = RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_IRC32KSTB;
    EXPECT_EQ(NX_SUCCESS,
              nx_gd32_watchdog_enable(&port, 32760031U, false, &observed));
    EXPECT_EQ(6U, FWDGT_PSC);
    EXPECT_EQ(4095U, FWDGT_RLD);
}
TEST_F(Gd470Watchdog, RejectsReloadPeriodsShorterThanTheHardwareFeedGuard) {
    RCU_RSTSCK = RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_IRC32KSTB;
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_gd32_watchdog_enable(&port, 156U, false, &observed));
    EXPECT_FALSE(observed.enabled);
    ASSERT_EQ(NX_SUCCESS,
              nx_gd32_watchdog_enable(&port, 157U, false, &observed));
    EXPECT_EQ(0U, FWDGT_PSC);
    EXPECT_EQ(2U, FWDGT_RLD);
}

TEST_F(Gd470Watchdog, EnabledStateRetainsFactsWithoutPhysicalBounds) {
    ASSERT_EQ(nx_gd32_watchdog_stop(&port), NX_SUCCESS);
    FMC_OBCTL0 = 0U;
    ASSERT_EQ(nx_gd32_watchdog_initialize(&port), NX_SUCCESS);
    DBG_CTL1 = DBG_CTL1_FWDGT_HOLD;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_gd32_watchdog_state(&port, &observed));
    EXPECT_TRUE(observed.enabled);
    EXPECT_TRUE(observed.irreversible);
    EXPECT_TRUE(observed.debug_freeze);
    EXPECT_EQ(0U, observed.minimum_timeout_us);
    EXPECT_EQ(0U, observed.maximum_timeout_us);
    TIMER_INTF(TIMER4) = TIMER_INTF_CH3IF;
    EXPECT_EQ(NX_SUCCESS, nx_gd32_watchdog_feed(&port));
}
TEST_F(Gd470Watchdog, ForeignPendingUpdateRejectsWithoutEnabling) {
    RCU_RSTSCK = RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_IRC32KSTB;
    FWDGT_STAT = FWDGT_STAT_PUD;
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_gd32_watchdog_enable(&port, 1000U, true, &observed));
    EXPECT_FALSE(enabled);
    EXPECT_EQ(0U, FWDGT_CTL);
}
TEST_F(Gd470Watchdog, DebugRefusalCannotEnableWatchdog) {
    RCU_RSTSCK = RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_IRC32KSTB;
    refuse_debug = true;
    EXPECT_EQ(NX_ERROR_IO,
              nx_gd32_watchdog_enable(&port, 1000U, true, &observed));
    EXPECT_FALSE(enabled);
    EXPECT_FALSE(observed.enabled);
}
TEST_F(Gd470Watchdog, PostActivationUpdateFailureRetainsEnabledOwner) {
    RCU_RSTSCK = RCU_RSTSCK_IRC32KEN | RCU_RSTSCK_IRC32KSTB;
    hold_update = true;
    EXPECT_EQ(NX_ERROR_IO,
              nx_gd32_watchdog_enable(&port, 1000U, true, &observed));
    EXPECT_TRUE(enabled);
    EXPECT_TRUE(observed.enabled);
    EXPECT_TRUE(observed.irreversible);
    EXPECT_EQ(NX_ERROR_STATE,
              nx_gd32_watchdog_enable(&port, 2000U, false, &observed));
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_gd32_watchdog_stop(&port));
    EXPECT_TRUE(port.initialized);
    EXPECT_NE(0U, RCU_RSTSCK & RCU_RSTSCK_IRC32KEN);
    TIMER_INTF(TIMER4) = TIMER_INTF_CH3IF;
    EXPECT_EQ(NX_SUCCESS, nx_gd32_watchdog_feed(&port));
}
TEST_F(Gd470Watchdog, FailedLsiRollbackRetainsLeaseAndCanRetryStop) {
    hold_lsi = true;
    refuse_lsi_release = true;
    EXPECT_EQ(NX_ERROR_IO,
              nx_gd32_watchdog_enable(&port, 1000U, false, &observed));
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_gd32_watchdog_enable(&port, 1000U, false, &observed));
    EXPECT_EQ(NX_ERROR_IO, nx_gd32_watchdog_stop(&port));
    refuse_lsi_release = false;
    EXPECT_EQ(NX_SUCCESS, nx_gd32_watchdog_stop(&port));
    EXPECT_EQ(0U, RCU_RSTSCK & RCU_RSTSCK_IRC32KEN);
}
TEST_F(Gd470Watchdog, OutputAliasCannotChangeProviderOrMmio) {
    EXPECT_EQ(NX_ERROR_INVALID, nx_gd32_watchdog_state(&port, &port.state));
    auto* out = reinterpret_cast<nx_watchdog_state_t*>(
        reinterpret_cast<uintptr_t>(&FMC_OBCTL0));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_gd32_watchdog_enable(&port, 1000U, true, out));
    EXPECT_EQ(FMC_OBCTL0_NWDG_HW, FMC_OBCTL0);
}
TEST_F(Gd470Watchdog, UnprivilegedCallsRejectBeforeRegisterWrites) {
    testing::StrictMock<
        testing::MockFunction<void(volatile uint32_t*, uint32_t)>>
        mock;
    EXPECT_CALL(mock, Call(testing::_, testing::_)).Times(0);
    writes = &mock;
    privileged = false;
    EXPECT_EQ(NX_ERROR_CONTEXT,
              nx_gd32_watchdog_enable(&port, 1000U, false, &observed));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_gd32_watchdog_feed(&port));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_gd32_watchdog_state(&port, &observed));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_gd32_watchdog_stop(&port));
}

TEST_F(Gd470Watchdog, OfficialCombinedHelperStartsIrreversibleCounter) {
    /* Execute untouched SDK source: its initial CCCC is an irreversible
     * hardware effect, so the combined helper is not reversible setup. */
    EXPECT_EQ(SUCCESS, fwdgt_config(7U, FWDGT_PSC_DIV4));
    EXPECT_TRUE(enabled);
    (void)FWDGT_STAT;
    EXPECT_EQ(feeds, 1U);
}

static void irc_rising_edges(unsigned count) {
    if ((RCU_APB1EN & RCU_APB1EN_TIMER4EN) == 0U ||
        TIMER_IRMP(TIMER4) != TIMER4_CI3_RMP_IRC32K ||
        (TIMER_CHCTL2(TIMER4) & TIMER_CHCTL2_CH3EN) == 0U ||
        (TIMER_CTL0(TIMER4) & TIMER_CTL0_CEN) == 0U)
        return;
    const unsigned divider = 1U << ((TIMER_CHCTL1(TIMER4) >> 10U) & 3U);
    capture_edges += count;
    if (capture_edges >= divider) {
        TIMER_INTF(TIMER4) |= TIMER_INTF_CH3IF;
        capture_edges %= divider;
    }
}

TEST_F(Gd470Watchdog, RepeatedFeedNeedsANewPrescaledIrcCapture) {
    ASSERT_EQ(NX_SUCCESS,
              nx_gd32_watchdog_enable(&port, 1000000U, false, &observed));
    const unsigned initial = feeds;
    nx_watchdog_port_t face{&nx_gd32_watchdog_ops, &port};
    EXPECT_EQ(NX_ERROR_STATE, nx_watchdog_port_feed(&face));
    EXPECT_EQ(feeds, initial);
    EXPECT_EQ(TIMER_IRMP(TIMER4), TIMER4_CI3_RMP_IRC32K);
    EXPECT_NE(TIMER_CHCTL2(TIMER4) & TIMER_CHCTL2_CH3EN, 0U);
    irc_rising_edges(7U);
    EXPECT_EQ(NX_ERROR_STATE, nx_watchdog_port_feed(&face));
    irc_rising_edges(1U);
    ASSERT_EQ(NX_SUCCESS, nx_watchdog_port_feed(&face));
    EXPECT_EQ(feeds, initial + 1U);
    EXPECT_EQ(NX_ERROR_STATE, nx_watchdog_port_feed(&face));
    EXPECT_EQ(feeds, initial + 1U);
}
TEST_F(Gd470Watchdog, ForeignTimerAndChangedClockRouteRejectReload) {
    RCU_APB1EN = RCU_APB1EN_TIMER4EN;
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_gd32_watchdog_enable(&port, 1000000U, false, &observed));
    EXPECT_FALSE(enabled);
    RCU_APB1EN = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_gd32_watchdog_enable(&port, 1000000U, false, &observed));
    TIMER_IRMP(TIMER4) = TIMER4_CI3_RMP_LXTAL;
    TIMER_INTF(TIMER4) = TIMER_INTF_CH3IF;
    const unsigned initial = feeds;
    EXPECT_EQ(NX_ERROR_STATE, nx_gd32_watchdog_feed(&port));
    EXPECT_EQ(feeds, initial);
}

TEST_F(Gd470Watchdog, FailedRearmCannotReplayThePreviousEligibilityFlag) {
    ASSERT_EQ(nx_gd32_watchdog_enable(&port, 1000000U, false, &observed),
              NX_SUCCESS);
    irc_rising_edges(8U);
    refuse_capture_clear = true;
    const unsigned initial = feeds;
    EXPECT_EQ(nx_gd32_watchdog_feed(&port), NX_ERROR_IO);
    EXPECT_EQ(feeds, initial + 1U);
    EXPECT_EQ(nx_gd32_watchdog_feed(&port), NX_ERROR_STATE);
    EXPECT_EQ(feeds, initial + 1U);
    refuse_capture_clear = false;
    EXPECT_EQ(nx_gd32_watchdog_feed(&port), NX_ERROR_STATE);
    irc_rising_edges(8U);
    EXPECT_EQ(nx_gd32_watchdog_feed(&port), NX_SUCCESS);
    EXPECT_EQ(feeds, initial + 2U);
}

TEST_F(Gd470Watchdog, FailedTimerRemapRestoresDormantTimerAndOscillator) {
    const uint32_t gate_before = RCU_APB1EN_TIMER3EN;
    RCU_APB1EN = gate_before;
    TIMER_CNT(TIMER4) = 12345U;
    TIMER_CAR(TIMER4) = 654321U;
    TIMER_CH3CV(TIMER4) = 110101U;
    refuse_remap = true;
    EXPECT_EQ(nx_gd32_watchdog_enable(&port, 200000U, true, &observed),
              NX_ERROR_IO);
    EXPECT_FALSE(enabled);
    EXPECT_FALSE(observed.enabled);
    EXPECT_EQ(RCU_APB1EN, gate_before);
    EXPECT_EQ(TIMER_CNT(TIMER4), 12345U);
    EXPECT_EQ(TIMER_CAR(TIMER4), 654321U);
    EXPECT_EQ(TIMER_CH3CV(TIMER4), 110101U);
    EXPECT_EQ(RCU_RSTSCK & RCU_RSTSCK_IRC32KEN, 0U);
    EXPECT_EQ(DBG_CTL1 & DBG_CTL1_FWDGT_HOLD, 0U);
    refuse_remap = false;
    EXPECT_EQ(nx_gd32_watchdog_enable(&port, 200000U, false, &observed),
              NX_SUCCESS);
}
