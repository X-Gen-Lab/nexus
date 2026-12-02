/**
 * \file            fwdgt_test.cpp
 * \brief           F403 watchdog timing, activation and held effects
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/fwdgt/fwdgt.h"
#include "gd32f403_dbg.h"
#include "gd32f403_fmc.h"
#include "gd32f403_fwdgt.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include <array>
#include <gtest/gtest.h>

namespace {
constexpr size_t option_index = 0x1cU / 4U;
constexpr size_t dbg_index = 0x04U / 4U;
constexpr size_t reset_index = 0x24U / 4U;
constexpr uint32_t software = static_cast<uint32_t>(OB_FWDGT_SW) << 2U;
constexpr uint32_t factory_trim = 0x10U << 3U;
std::array<uint32_t, 4> watchdog;
std::array<uint32_t, 32> flash, rcu;
std::array<uint32_t, 3> dbg;
bool privileged, exception, clock_live, hold_irc, hold_shadow, hold_time;
unsigned enables, reloads;
nx_time_us_t current, last_key;
} /* namespace */

extern "C" volatile uint32_t* nx_test_gd403_fwdgt_register(uint32_t address) {
    if (address >= FWDGT && address < FWDGT + sizeof(watchdog))
        return &watchdog[(address - FWDGT) / 4U];
    if (address >= FMC && address < FMC + sizeof(flash))
        return &flash[(address - FMC) / 4U];
    if (address >= RCU && address < RCU + sizeof(rcu))
        return &rcu[(address - RCU) / 4U];
    if (address >= DBG && address < DBG + sizeof(dbg))
        return &dbg[(address - DBG) / 4U];
    ADD_FAILURE() << "Unexpected MMIO 0x" << std::hex << address;
    return &watchdog[0];
}
extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}
extern "C" bool nx_arch_in_isr(void) {
    return exception;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" void nx_arch_dsb(void) {
    if ((rcu[reset_index] & RCU_RSTSCK_IRC40KEN) && !hold_irc)
        rcu[reset_index] |= RCU_RSTSCK_IRC40KSTB;
    else
        rcu[reset_index] &= ~static_cast<uint32_t>(RCU_RSTSCK_IRC40KSTB);
}
extern "C" bool nx_gd403_system_ready(void) {
    return clock_live;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return !clock_live ? NX_DEADLINE_NEVER : (hold_time ? current : current++);
}
extern "C" void __real_fwdgt_enable(void);
extern "C" void __wrap_fwdgt_enable(void) {
    __real_fwdgt_enable();
    ++enables;
    if (hold_shadow)
        watchdog[3] = FWDGT_STAT_PUD | FWDGT_STAT_RUD;
}
extern "C" void __real_fwdgt_counter_reload(void);
extern "C" void __wrap_fwdgt_counter_reload(void) {
    __real_fwdgt_counter_reload();
    ++reloads;
    last_key = current;
}

namespace {
class IndependentFwdgt : public testing::Test {
  protected:
    nx_gd403_fwdgt_t owner{};
    nx_watchdog_port_t face{&nx_gd403_fwdgt_ops, &owner};
    nx_watchdog_state_t state{};

    void SetUp() override {
        watchdog = {0U, 0U, 4095U, 0U};
        flash = {};
        rcu = {};
        rcu[0] = factory_trim;
        dbg = {};
        flash[option_index] = software;
        privileged = clock_live = true;
        exception = hold_irc = hold_shadow = hold_time = false;
        enables = reloads = 0U;
        current = 10U;
        last_key = 0U;
    }
    void Prepare() {
        ASSERT_EQ(nx_gd403_fwdgt_prepare(&owner), NX_SUCCESS);
    }
    void Enable() {
        Prepare();
        ASSERT_EQ(nx_watchdog_port_enable(&face, 10000U, false, &state),
                  NX_SUCCESS);
    }
};

TEST_F(IndependentFwdgt, TimeoutRoundsUpUsingDocumentedCounterFormula) {
    Enable();
    EXPECT_EQ(watchdog[1], FWDGT_PSC_DIV4);
    EXPECT_EQ(watchdog[2], 100U);
    EXPECT_EQ(enables, 1U);
    EXPECT_EQ(reloads, 1U);
    EXPECT_TRUE(state.enabled);
    EXPECT_TRUE(state.irreversible);
    EXPECT_LT(state.minimum_timeout_us, 10000U);
    EXPECT_GT(state.maximum_timeout_us, 10000U);
    EXPECT_EQ(nx_gd403_fwdgt_close(&owner), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_watchdog_port_enable(&face, 10000U, false, &state),
              NX_ERROR_STATE);
    EXPECT_EQ(enables, 1U);
}

TEST_F(IndependentFwdgt, InterReloadSpacingIncludesTimebaseQuantization) {
    Enable();
    hold_time = true;
    current = last_key + 511U;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(reloads, 1U);
    current = last_key + 512U;
    exception = true;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_SUCCESS);
    EXPECT_EQ(reloads, 2U);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(reloads, 2U);
}

TEST_F(IndependentFwdgt, UnavailableOrRebasedTimebaseRejectsReload) {
    Enable();
    current = last_key + 900U;
    clock_live = false;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    clock_live = true;
    current = last_key - 1U;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    rcu[reset_index] = RCU_RSTSCK_IRC40KEN;
    current = last_key + 900U;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(reloads, 1U);
}

TEST_F(IndependentFwdgt, TrimChangeRequiresFreshGuardAfterRestoringClock) {
    Prepare();
    rcu[0] = factory_trim + 8U;
    EXPECT_EQ(nx_watchdog_port_enable(&face, 10000U, false, &state),
              NX_ERROR_STATE);
    ASSERT_EQ(enables, 0U);
    rcu[0] = factory_trim;
    ASSERT_EQ(nx_watchdog_port_enable(&face, 10000U, false, &state),
              NX_SUCCESS);
    hold_time = true;
    current = last_key + 1024U;
    rcu[0] = factory_trim + 8U;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    rcu[0] = factory_trim;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    current += 512U;
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_SUCCESS);
    EXPECT_EQ(reloads, 2U);
}

TEST_F(IndependentFwdgt, InvalidOptionCopyPreservesUnknownObservation) {
    flash[option_index] = software | FMC_OBSTAT_OBERR;
    EXPECT_EQ(nx_gd403_fwdgt_prepare(&owner), NX_ERROR_IO);
    state.minimum_timeout_us = 555U;
    state.enabled = true;
    EXPECT_EQ(nx_watchdog_port_state(&face, &state), NX_ERROR_IO);
    EXPECT_TRUE(state.enabled);
    EXPECT_EQ(state.minimum_timeout_us, 555U);
    EXPECT_EQ(nx_watchdog_port_enable(&face, 10000U, false, &state),
              NX_ERROR_IO);
    EXPECT_TRUE(state.enabled);
    EXPECT_EQ(state.minimum_timeout_us, 555U);
    EXPECT_EQ(nx_gd403_fwdgt_close(&owner), NX_ERROR_IO);
    EXPECT_EQ(enables, 0U);
}

TEST_F(IndependentFwdgt,
       FailedOscillatorStartRestoresOnlyItsGateAndKeepsCause) {
    Prepare();
    hold_irc = true;
    rcu[reset_index] = RCU_RSTSCK_PORRSTF | RCU_RSTSCK_FWDGTRSTF;
    EXPECT_EQ(nx_watchdog_port_enable(&face, 10000U, true, &state),
              NX_ERROR_IO);
    EXPECT_EQ(rcu[reset_index], RCU_RSTSCK_PORRSTF | RCU_RSTSCK_FWDGTRSTF);
    EXPECT_EQ(enables, 0U);
    EXPECT_EQ(reloads, 0U);
    EXPECT_FALSE(state.enabled);
    EXPECT_EQ(nx_gd403_fwdgt_close(&owner), NX_SUCCESS);
}

TEST_F(IndependentFwdgt, FailedShadowProgrammingRemainsIrreversible) {
    Prepare();
    hold_shadow = true;
    EXPECT_EQ(nx_watchdog_port_enable(&face, 10000U, true, &state),
              NX_ERROR_IO);
    EXPECT_TRUE(state.enabled);
    EXPECT_TRUE(state.irreversible);
    EXPECT_EQ(state.minimum_timeout_us, 0U);
    EXPECT_EQ(state.maximum_timeout_us, 0U);
    EXPECT_NE(dbg[dbg_index] & DBG_CTL0_FWDGT_HOLD, 0U);
    EXPECT_EQ(reloads, 0U);
    EXPECT_EQ(nx_watchdog_port_state(&face, &state), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd403_fwdgt_close(&owner), NX_ERROR_UNSUPPORTED);
    EXPECT_NE(rcu[reset_index] & RCU_RSTSCK_IRC40KEN, 0U);
}

TEST_F(IndependentFwdgt, AutomaticWatchdogRemainsObservedWithoutFeedingIt) {
    flash[option_index] = 0U;
    EXPECT_EQ(nx_gd403_fwdgt_prepare(&owner), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_watchdog_port_state(&face, &state), NX_ERROR_UNSUPPORTED);
    EXPECT_TRUE(state.enabled);
    EXPECT_TRUE(state.irreversible);
    EXPECT_EQ(nx_watchdog_port_feed(&face), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd403_fwdgt_close(&owner), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(enables, 0U);
    EXPECT_EQ(reloads, 0U);
}

TEST_F(IndependentFwdgt, MaximumAndInvalidRequestsStayInsideHardwareCapacity) {
    Prepare();
    EXPECT_EQ(nx_watchdog_port_enable(&face, 9999U, false, &state),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_watchdog_port_enable(&face, 26208026U, false, &state),
              NX_ERROR_INVALID);
    EXPECT_EQ(enables, 0U);
    ASSERT_EQ(nx_watchdog_port_enable(&face, 26208025U, true, &state),
              NX_SUCCESS);
    EXPECT_EQ(watchdog[1], FWDGT_PSC_DIV256);
    EXPECT_EQ(watchdog[2], 4095U);
    EXPECT_TRUE(state.debug_freeze);
}
} /* namespace */
