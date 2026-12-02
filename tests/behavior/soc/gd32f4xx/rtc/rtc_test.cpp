/**
 * \file            rtc_test.cpp
 * \brief           GD32F470 retained-calendar register model
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_pmu.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_rtc.h"
#include "nexus/arch/arch.h"
#include "nexus/io/rtc_aux.h"
#include "rtc.h"
#include <array>
#include <gtest/gtest.h>

namespace {
std::array<uint32_t, 64> bank, rcu, pmu;
uint32_t* previous;
uint32_t old_value;
bool drop_source;
bool unlocked, first_key, stalled, no_init, stick_init, hold_access,
    foreign_time, live, in_isr;
unsigned calls, backup_changes, calendar_writes;
nx_time_us_t timer_us;
constexpr unsigned time_i = 0, date_i = 1, ctl_i = 2, stat_i = 3, psc_i = 4,
                   key_i = 9, ss_i = 10, bkp_i = 20;
constexpr unsigned gate_i = 0x40 / 4, bd_i = 0x70 / 4;

void hardware() {
    if (previous && *previous != old_value) {
        if (previous == &bank[key_i]) {
            if (*previous == RTC_UNLOCK_KEY1) {
                first_key = true;
                unlocked = false;
            } else {
                unlocked = first_key && *previous == RTC_UNLOCK_KEY2;
                first_key = false;
            }
        } else if (previous == &bank[bkp_i]) {
            EXPECT_NE(pmu[0] & PMU_CTL_BKPWEN, 0U);
            ++backup_changes;
        } else if (previous == &bank[time_i] || previous == &bank[date_i]) {
            EXPECT_NE(pmu[0] & PMU_CTL_BKPWEN, 0U);
            EXPECT_TRUE(unlocked);
            EXPECT_NE(bank[stat_i] & RTC_STAT_INITF, 0U);
            ++calendar_writes;
            if (foreign_time && previous == &bank[time_i])
                *previous = old_value;
        } else if (previous == &bank[stat_i]) {
            EXPECT_TRUE(unlocked);
            EXPECT_NE(pmu[0] & PMU_CTL_BKPWEN, 0U);
        } else if (previous == &pmu[0] && hold_access &&
                   (old_value & PMU_CTL_BKPWEN)) {
            *previous |= PMU_CTL_BKPWEN;
        }
    }
    if (bank[stat_i] & RTC_STAT_INITM) {
        if (drop_source)
            rcu[bd_i] &= ~static_cast<uint32_t>(RCU_BDCTL_RTCEN);
        if (!no_init && !drop_source)
            bank[stat_i] |= RTC_STAT_INITF;
    } else if (!stick_init)
        bank[stat_i] &= ~static_cast<uint32_t>(RTC_STAT_INITF);
    if (++calls % 97 == 0 && !stalled && !(bank[stat_i] & RTC_STAT_INITF))
        bank[ss_i] = (bank[ss_i] - 1U) & 255U;
    previous = nullptr;
}

class Retained : public ::testing::Test {
  protected:
    nx_gd470_rtc_t s{};
    nx_rtc_port_t port{&nx_gd470_rtc_ops, &s};
    const nx_rtc_calendar_t leap{0, 2, 29, 2, 23, 59, 58};
    nx_rtc_snapshot_t result{};
    void SetUp() override {
        bank = {};
        rcu = {};
        pmu = {};
        previous = nullptr;
        old_value = 0;
        unlocked = first_key = stalled = no_init = stick_init = hold_access =
            foreign_time = in_isr = false;
        live = true;
        drop_source = false;
        calls = backup_changes = calendar_writes = 0;
        timer_us = 1;
        rcu[bd_i] = RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB | RCU_RTCSRC_LXTAL |
                    RCU_BDCTL_RTCEN;
        bank[ctl_i] = RTC_CTL_BPSHAD;
        bank[psc_i] = 0x7f00ffU;
        bank[ss_i] = 212U;
        bank[date_i] = DATE_YR(0U) | DATE_DOW(1U) | DATE_MON(1U) | DATE_DAY(1U);
        bank[bkp_i] = NX_GD470_RTC_COMMISSIONED;
        bank[bkp_i + 1] = 0x1234U;
        bank[key_i] = RTC_LOCK_KEY;
    }
};
} /* namespace */
extern "C" volatile uint32_t* nx_test_rtc_register(uint32_t a) {
    hardware();
    if (a >= RTC_BASE && a < RTC_BASE + sizeof(bank))
        previous = &bank[(a - RTC_BASE) / 4];
    else if (a >= RCU_BASE && a < RCU_BASE + sizeof(rcu))
        previous = &rcu[(a - RCU_BASE) / 4];
    else if (a >= PMU_BASE && a < PMU_BASE + sizeof(pmu)) {
        EXPECT_NE(rcu[gate_i] & RCU_APB1EN_PMUEN, 0U);
        previous = &pmu[(a - PMU_BASE) / 4];
    } else {
        ADD_FAILURE() << "unexpected " << a;
        previous = &bank.back();
    }
    old_value = *previous;
    return previous;
}
extern "C" void nx_test_unselected_sleep(void) {
    ADD_FAILURE() << "unexpected sleep call";
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return in_isr;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" bool nx_gd32_system_ready(void) {
    return live;
}
extern "C" void nx_arch_dsb(void) {
    hardware();
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    timer_us += 5;
    return timer_us;
}

TEST_F(Retained, AdoptsYearZeroOnlyWithMarkerAndAdvancingCrystal) {
    bank[bkp_i] = 0;
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, false, 12000U, 65536U, false, false),
              NX_ERROR_STATE);
    hardware();
    bank[bkp_i] = NX_GD470_RTC_COMMISSIONED;
    stalled = true;
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, false, 12000U, 65536U, false, false),
              NX_ERROR_TIMEOUT);
    stalled = false;
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, false, 12000U, 65536U, false, false),
              NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_read(&port, &result), NX_SUCCESS);
    EXPECT_EQ(result.calendar.year, 0U);
    EXPECT_EQ(result.domain.identity, &s);
    EXPECT_EQ(result.domain.generation, 1U);
    EXPECT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(backup_changes, 0U);
    EXPECT_EQ(rcu[gate_i], 0U);
}
TEST_F(Retained, SetsLeapDateAndRestoresProtectionLeavingOtherBackupUntouched) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_read(&port, &result), NX_SUCCESS);
    EXPECT_EQ(result.domain.generation, 2U);
    EXPECT_EQ(result.calendar.day, 29U);
    EXPECT_EQ(result.calendar.hour, 23U);
    EXPECT_EQ(result.calendar.second, 58U);
    EXPECT_EQ(backup_changes, 2U);
    EXPECT_EQ(calendar_writes, 2U);
    EXPECT_EQ(bank[bkp_i + 1], 0x1234U);
    EXPECT_EQ(rcu[gate_i], 0U);
    EXPECT_EQ(pmu[0], 0U);
    EXPECT_FALSE(unlocked);
}
TEST_F(Retained, FailedInitInvalidatesRetainedDateAndExplicitRedoRecommits) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    no_init = true;
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_TIMEOUT);
    EXPECT_EQ(bank[bkp_i], 0U);
    EXPECT_EQ(calendar_writes, 0U);
    EXPECT_EQ(s.generation, 1U);
    result.calendar.day = 22U;
    EXPECT_EQ(nx_rtc_port_read(&port, &result), NX_ERROR_STATE);
    EXPECT_EQ(result.calendar.day, 22U);
    nx_gd470_rtc_t fresh{};
    EXPECT_EQ(nx_gd470_rtc_prepare(&fresh, true, 12000U, 65536U, false, false),
              NX_ERROR_STATE);
    no_init = false;
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_SUCCESS);
    EXPECT_EQ(s.generation, 2U);
    EXPECT_EQ(bank[bkp_i], NX_GD470_RTC_COMMISSIONED);
}
TEST_F(Retained, PartialWriteCanBeAbortedWithoutInventingRetainedTime) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    foreign_time = true;
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_IO);
    ASSERT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    EXPECT_EQ(bank[bkp_i], 0U);
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_ERROR_STATE);
    EXPECT_FALSE(unlocked);
    EXPECT_EQ(pmu[0], 0U);
}
TEST_F(Retained, ForeignWriteWindowAndMalformedBcdProduceNoEffects) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    rcu[gate_i] = RCU_APB1EN_PMUEN;
    pmu[0] = PMU_CTL_BKPWEN;
    EXPECT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_BUSY);
    EXPECT_EQ(backup_changes, 0U);
    EXPECT_EQ(pmu[0], PMU_CTL_BKPWEN);
    bank[time_i] = 0x0aU;
    result.calendar.day = 18;
    EXPECT_EQ(nx_rtc_port_read(&port, &result), NX_ERROR_IO);
    EXPECT_EQ(result.calendar.day, 18U);
}
TEST_F(Retained, CloseRetainsFailedProtectionUntilRetry) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    hold_access = true;
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_IO);
    EXPECT_TRUE(s.access);
    EXPECT_TRUE(s.gate);
    EXPECT_EQ(nx_rtc_port_stop(&port), NX_ERROR_IO);
    hold_access = false;
    ASSERT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    EXPECT_FALSE(s.access);
    EXPECT_FALSE(s.gate);
    EXPECT_EQ(pmu[0], 0U);
}
TEST_F(Retained, SourceShapeContextAndStaleGenerationAreChecked) {
    rcu[bd_i] |= RCU_BDCTL_LXTALBPS;
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_ERROR_STATE);
    rcu[bd_i] &= ~static_cast<uint32_t>(RCU_BDCTL_LXTALBPS);
    in_isr = true;
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_ERROR_CONTEXT);
    in_isr = false;
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    EXPECT_EQ(s.generation, 2U);
    s.generation = UINT64_MAX;
    EXPECT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_EXHAUSTED);
    EXPECT_EQ(calendar_writes, 0U);
}

TEST_F(Retained,
       StuckInitWithdrawalRestoresWriteBarrierAndRetriesAfterHardwareRelease) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    stick_init = true;
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_IO);
    EXPECT_TRUE(s.init);
    EXPECT_FALSE(s.access);
    EXPECT_FALSE(s.gate);
    EXPECT_EQ(pmu[0], 0U);
    EXPECT_EQ(bank[bkp_i], 0U);
    EXPECT_EQ(nx_rtc_port_stop(&port), NX_ERROR_IO);
    stick_init = false;
    ASSERT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    EXPECT_FALSE(s.init);
}

TEST_F(Retained, BackupGateClosesOnSourceLossAndWpkIsRelockedOnRecovery) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    drop_source = true;
    EXPECT_EQ(nx_rtc_port_set(&port, &leap), NX_ERROR_IO);
    EXPECT_TRUE(s.init);
    EXPECT_TRUE(s.lock);
    EXPECT_FALSE(s.access);
    EXPECT_FALSE(s.gate);
    EXPECT_EQ(bank[bkp_i], 0U);
    EXPECT_EQ(pmu[0], 0U);
    EXPECT_EQ(nx_rtc_port_stop(&port), NX_ERROR_IO);
    drop_source = false;
    rcu[bd_i] |= RCU_BDCTL_RTCEN;
    ASSERT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    EXPECT_FALSE(unlocked);
    EXPECT_FALSE(s.lock);
    EXPECT_FALSE(s.init);
}

TEST_F(Retained, ExplicitProbeBudgetsAndClockModesGateAccess) {
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 1U, false, false),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 1U, 65536U, false, false),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, true, false),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, true),
              NX_ERROR_INVALID);
    bank[0x3cU / 4U] = 1U;
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_ERROR_STATE);
    bank[0x3cU / 4U] = 0U;
    bank[ctl_i] |= RTC_CTL_CS;
    EXPECT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_ERROR_STATE);
    EXPECT_EQ(backup_changes, 0U);
    EXPECT_EQ(calendar_writes, 0U);
}

TEST_F(Retained, InvalidDateDoesNotAcquirePmuAndPreEnabledPmuStaysEnabled) {
    ASSERT_EQ(nx_gd470_rtc_prepare(&s, true, 12000U, 65536U, false, false),
              NX_SUCCESS);
    nx_rtc_calendar_t invalid = leap;
    invalid.year = 1U;
    EXPECT_EQ(nx_rtc_port_set(&port, &invalid), NX_ERROR_INVALID);
    EXPECT_EQ(backup_changes, 0U);
    rcu[gate_i] = RCU_APB1EN_PMUEN | 4U;
    ASSERT_EQ(nx_rtc_port_set(&port, &leap), NX_SUCCESS);
    EXPECT_EQ(rcu[gate_i], RCU_APB1EN_PMUEN | 4U);
    EXPECT_EQ(pmu[0], 0U);
    const nx_rtc_alarm_t pattern{1, 0, 0, 0};
    EXPECT_EQ(nx_rtc_port_alarm_b(&port, true, &pattern), NX_ERROR_UNSUPPORTED);
}
