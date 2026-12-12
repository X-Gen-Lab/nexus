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
bool drop_source, alarm_stalled, late_wakeup;
struct AlarmRam {
    nx_gd470_alarm_rtc_t state;
    nx_rtc_snapshot_t snapshot;
    uint32_t events;
};
AlarmRam alarm_ram;
#ifdef NX_GD470_RTC_SMOOTH
struct SmoothRam {
    nx_gd470_smooth_rtc_t state;
    nx_rtc_calibration_t settings;
    nx_rtc_snapshot_t snapshot;
};
SmoothRam smooth_ram;
bool drop_compensation, busy_on_unlock, invalid_time, invalid_time_on_unlock;
unsigned compensation_writes, compensation_delay_reads,
    compensation_readback_delay;
uint32_t next_compensation;
constexpr unsigned smooth_i = 0x3c / 4;
#endif
bool unlocked, first_key, stalled, no_init, stick_init, hold_access,
    foreign_time, live, in_isr;
unsigned calls, backup_changes, calendar_writes;
nx_time_us_t timer_us;
constexpr unsigned time_i = 0, date_i = 1, ctl_i = 2, stat_i = 3, psc_i = 4,
                   key_i = 9, ss_i = 10, bkp_i = 20;
constexpr unsigned alarm_td_i = 0x20 / 4, alarm_ss_i = 0x48 / 4;
constexpr uint32_t w0c = RTC_STAT_TP1F | RTC_STAT_TP0F | RTC_STAT_TSOVRF |
                         RTC_STAT_TSF | RTC_STAT_WTF | RTC_STAT_ALRM1F |
                         RTC_STAT_ALRM0F | RTC_STAT_RSYNF;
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
#ifdef NX_GD470_RTC_SMOOTH
                if (unlocked && busy_on_unlock)
                    bank[stat_i] |= RTC_STAT_SCPF;
                if (unlocked && invalid_time_on_unlock)
                    invalid_time = true;
#endif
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
            uint32_t before = old_value;
            if (late_wakeup) {
                before |= RTC_STAT_WTF;
                late_wakeup = false;
            }
            *previous = (before & ~(w0c | RTC_STAT_INITM)) |
                        (before & *previous & w0c) |
                        (*previous & RTC_STAT_INITM);
        } else if (previous == &bank[alarm_td_i] ||
                   previous == &bank[alarm_ss_i] || previous == &bank[ctl_i]) {
            EXPECT_TRUE(unlocked);
            EXPECT_NE(pmu[0] & PMU_CTL_BKPWEN, 0U);
            if (previous != &bank[ctl_i]) {
                EXPECT_EQ(bank[ctl_i] & RTC_CTL_ALRM1EN, 0U);
                EXPECT_NE(bank[stat_i] & RTC_STAT_ALRM1WF, 0U);
            }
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
    if (alarm_stalled || (bank[ctl_i] & RTC_CTL_ALRM1EN) != 0U)
        bank[stat_i] &= ~static_cast<uint32_t>(RTC_STAT_ALRM1WF);
    else
        bank[stat_i] |= RTC_STAT_ALRM1WF;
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
        drop_source = alarm_stalled = late_wakeup = false;
        alarm_ram = {};
#ifdef NX_GD470_RTC_SMOOTH
        smooth_ram = {};
        compensation_writes = 0U;
        drop_compensation = busy_on_unlock = invalid_time =
            invalid_time_on_unlock = false;
        compensation_delay_reads = compensation_readback_delay =
            next_compensation = 0U;
#endif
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
#ifdef NX_GD470_RTC_SMOOTH
    if (previous == &bank[smooth_i] && compensation_readback_delay != 0U &&
        --compensation_readback_delay == 0U)
        bank[smooth_i] = next_compensation;
#endif
    old_value = *previous;
    return previous;
}
extern "C" uintptr_t nx_test_alarm_ram_start(void) {
    return reinterpret_cast<uintptr_t>(&alarm_ram);
}
extern "C" uintptr_t nx_test_alarm_ram_end(void) {
    return nx_test_alarm_ram_start() + sizeof(alarm_ram);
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
#ifdef NX_GD470_RTC_SMOOTH
    if (invalid_time)
        return NX_DEADLINE_NEVER;
#endif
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

namespace {
class AlarmB : public Retained {
  protected:
    nx_gd470_alarm_rtc_t& state = alarm_ram.state;
    const nx_rtc_port_t alarm{&nx_gd470_alarm_rtc_ops, &state};
    const nx_rtc_alarm_t pattern{15U, 12U, 30U, 0U};
};
} /* namespace */

TEST_F(AlarmB, AdoptionPreservesRetainedComparatorAndPendingEvents) {
    bank[alarm_td_i] = 0x15123400U;
    bank[alarm_ss_i] = 0x01000002U;
    bank[stat_i] = RTC_STAT_ALRM1F | RTC_STAT_ALRM0F;
    ASSERT_EQ(nx_gd470_alarm_prepare(&state), NX_SUCCESS);
    EXPECT_EQ(nx_rtc_port_events(&alarm, &alarm_ram.events), NX_SUCCESS);
    EXPECT_EQ(alarm_ram.events, NX_RTC_EVENT_ALARM_B);
    EXPECT_EQ(nx_rtc_port_alarm_b(&alarm, true, &pattern), NX_ERROR_BUSY);
    EXPECT_EQ(nx_rtc_port_alarm_b(&alarm, false, &pattern), NX_SUCCESS);
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_SUCCESS);
    EXPECT_EQ(bank[alarm_td_i], 0x15123400U);
    EXPECT_EQ(bank[alarm_ss_i], 0x01000002U);
    EXPECT_EQ(bank[stat_i] & (RTC_STAT_ALRM1F | RTC_STAT_ALRM0F),
              RTC_STAT_ALRM1F | RTC_STAT_ALRM0F);
    EXPECT_EQ(rcu[gate_i], 0U);
}

TEST_F(AlarmB, RejectsAlreadyEnabledForeignComparatorWithoutChangingIt) {
    bank[ctl_i] |= RTC_CTL_ALRM1EN;
    ASSERT_EQ(nx_gd470_alarm_prepare(&state), NX_ERROR_STATE);
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_SUCCESS);
    EXPECT_NE(bank[ctl_i] & RTC_CTL_ALRM1EN, 0U);
    EXPECT_EQ(rcu[gate_i], 0U);
}

TEST_F(AlarmB, AcknowledgePreservesLatePeerAndEnablingDoesNotArmIrq) {
    ASSERT_EQ(nx_gd470_alarm_prepare(&state), NX_SUCCESS);
    hardware();
    bank[stat_i] |= RTC_STAT_ALRM1F | RTC_STAT_ALRM0F;
    late_wakeup = true;
    ASSERT_EQ(nx_rtc_port_acknowledge(&alarm, NX_RTC_EVENT_ALARM_B),
              NX_SUCCESS);
    EXPECT_EQ(bank[stat_i] & (RTC_STAT_ALRM0F | RTC_STAT_ALRM1F | RTC_STAT_WTF),
              RTC_STAT_ALRM0F | RTC_STAT_WTF);
    EXPECT_EQ(nx_rtc_port_acknowledge(&alarm, NX_RTC_EVENT_WAKEUP),
              NX_ERROR_INVALID);
    ASSERT_EQ(nx_rtc_port_alarm_b(&alarm, true, &pattern), NX_SUCCESS);
    EXPECT_EQ(bank[ctl_i], RTC_CTL_BPSHAD | RTC_CTL_ALRM1EN);
    EXPECT_EQ(bank[alarm_td_i], 0x15123000U);
    EXPECT_EQ(bank[alarm_ss_i], 0U);
    EXPECT_EQ(nx_rtc_port_read(&alarm, &alarm_ram.snapshot), NX_SUCCESS);
    EXPECT_EQ(alarm_ram.snapshot.calendar.day, 1U);
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_SUCCESS);
    EXPECT_EQ(bank[ctl_i], RTC_CTL_BPSHAD);
    EXPECT_EQ(rcu[gate_i], 0U);
    EXPECT_EQ(pmu[0], 0U);
    EXPECT_FALSE(unlocked);
}

TEST_F(AlarmB, ReadyTimeoutRetainsOwnerUntilStopCanRecheckHardware) {
    ASSERT_EQ(nx_gd470_alarm_prepare(&state), NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_alarm_b(&alarm, true, &pattern), NX_SUCCESS);
    alarm_stalled = true;
    EXPECT_EQ(nx_rtc_port_alarm_b(&alarm, false, &pattern), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_rtc_port_events(&alarm, &alarm_ram.events), NX_ERROR_STATE);
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_gd470_alarm_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[gate_i], 0U);
    alarm_stalled = false;
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_SUCCESS);
    EXPECT_EQ(bank[ctl_i], RTC_CTL_BPSHAD);
    EXPECT_EQ(nx_gd470_alarm_prepare(&state), NX_SUCCESS);
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_SUCCESS);
}

TEST_F(AlarmB, OutputStorageCannotAliasRtcAndSourceLossRetainsComparator) {
    ASSERT_EQ(nx_gd470_alarm_prepare(&state), NX_SUCCESS);
    ASSERT_EQ(nx_rtc_port_alarm_b(&alarm, true, &pattern), NX_SUCCESS);
    EXPECT_EQ(nx_rtc_port_events(&alarm, &bank[ctl_i]), NX_ERROR_INVALID);
    const uint32_t clock = rcu[bd_i];
    rcu[bd_i] &= ~static_cast<uint32_t>(RCU_BDCTL_RTCEN);
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_ERROR_IO);
    EXPECT_NE(bank[ctl_i] & RTC_CTL_ALRM1EN, 0U);
    rcu[bd_i] = clock;
    EXPECT_EQ(nx_rtc_port_stop(&alarm), NX_SUCCESS);
    EXPECT_EQ(bank[ctl_i], RTC_CTL_BPSHAD);
}

#ifdef NX_GD470_RTC_SMOOTH
extern "C" void nx_test_smooth_program(uint32_t value) {
    hardware();
    EXPECT_TRUE(unlocked);
    EXPECT_NE(pmu[0] & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(bank[stat_i] & (RTC_STAT_INITF | RTC_STAT_SCPF), 0U);
    ++compensation_writes;
    if (!drop_compensation) {
        next_compensation = value;
        compensation_readback_delay = compensation_delay_reads;
        if (compensation_readback_delay == 0U)
            bank[smooth_i] = value;
        bank[stat_i] |= RTC_STAT_SCPF;
    }
}
extern "C" uintptr_t nx_test_smooth_ram_start(void) {
    return reinterpret_cast<uintptr_t>(&smooth_ram);
}
extern "C" uintptr_t nx_test_smooth_ram_end(void) {
    return nx_test_smooth_ram_start() + sizeof(smooth_ram);
}

namespace {
class SmoothCalibration : public Retained {
  protected:
    nx_rtc_port_t smooth{&nx_gd470_smooth_rtc_ops, &smooth_ram.state};

    void open() {
        ASSERT_EQ(nx_gd470_smooth_prepare(&smooth_ram.state), NX_SUCCESS);
        EXPECT_EQ(compensation_writes, 0U);
    }
    nx_result_t program(uint16_t mask, uint8_t seconds = 32U,
                        bool add = false) {
        smooth_ram.settings = {NX_RTC_CALIBRATION_SMOOTH, mask, seconds, add,
                               false};
        return nx_rtc_port_calibrate(&smooth, &smooth_ram.settings);
    }
};
} /* namespace */

TEST_F(SmoothCalibration, AdoptRetainedTrimEvenWhileWindowIsPending) {
    bank[smooth_i] = RTC_HRFC_CWND16 | 12U;
    bank[stat_i] = RTC_STAT_SCPF;
    open();
    ASSERT_EQ(nx_rtc_port_read(&smooth, &smooth_ram.snapshot), NX_SUCCESS);
    EXPECT_EQ(smooth_ram.snapshot.calendar.month, 1U);
    EXPECT_EQ(nx_gd470_smooth_close(&smooth_ram.state), NX_SUCCESS);
    EXPECT_EQ(bank[smooth_i], RTC_HRFC_CWND16 | 12U);
    EXPECT_EQ(compensation_writes, 0U);
}

TEST_F(SmoothCalibration, ProgramOnlyObservedHrfAndLeaveClockEpochUntouched) {
    bank[stat_i] |= RTC_STAT_ALRM0F | RTC_STAT_TP1F;
    open();
    ASSERT_EQ(nx_rtc_port_read(&smooth, &smooth_ram.snapshot), NX_SUCCESS);
    const auto epoch = smooth_ram.snapshot.domain.generation;
    EXPECT_EQ(program(20U, 8U), NX_SUCCESS);
    EXPECT_EQ(bank[smooth_i], RTC_HRFC_CWND8 | 20U);
    EXPECT_EQ(bank[stat_i] & (RTC_STAT_ALRM0F | RTC_STAT_TP1F),
              RTC_STAT_ALRM0F | RTC_STAT_TP1F);
    EXPECT_EQ(bank[bkp_i], NX_GD470_RTC_COMMISSIONED);
    EXPECT_EQ(calendar_writes, 0U);
    EXPECT_EQ(compensation_writes, 1U);
    EXPECT_EQ(pmu[0] & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(rcu[gate_i] & RCU_APB1EN_PMUEN, 0U);
    EXPECT_FALSE(unlocked);
    ASSERT_EQ(nx_rtc_port_read(&smooth, &smooth_ram.snapshot), NX_SUCCESS);
    EXPECT_EQ(smooth_ram.snapshot.domain.generation, epoch);
}

TEST_F(SmoothCalibration, RejectErratumAndInvalidWindowBeforeOpeningBackup) {
    open();
    EXPECT_EQ(program(1U, 16U), NX_ERROR_INVALID);
    EXPECT_EQ(program(2U, 8U), NX_ERROR_INVALID);
    EXPECT_EQ(program(512U), NX_ERROR_INVALID);
    EXPECT_EQ(program(0U, 4U), NX_ERROR_INVALID);
    EXPECT_EQ(program(12U, 16U, true), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(compensation_writes, 0U);
    EXPECT_EQ(rcu[gate_i] & RCU_APB1EN_PMUEN, 0U);
    EXPECT_FALSE(unlocked);
}

TEST_F(SmoothCalibration, PendingBeforeOrDuringUnlockNeverOverwritesTrim) {
    open();
    bank[stat_i] |= RTC_STAT_SCPF;
    EXPECT_EQ(program(12U), NX_ERROR_BUSY);
    EXPECT_EQ(bank[smooth_i], 0U);
    EXPECT_EQ(compensation_writes, 0U);
    hardware();
    bank[stat_i] &= ~static_cast<uint32_t>(RTC_STAT_SCPF);
    busy_on_unlock = true;
    EXPECT_EQ(program(12U), NX_ERROR_BUSY);
    EXPECT_EQ(bank[smooth_i], 0U);
    EXPECT_EQ(compensation_writes, 0U);
    EXPECT_EQ(pmu[0] & PMU_CTL_BKPWEN, 0U);
    EXPECT_FALSE(unlocked);
}

TEST_F(SmoothCalibration, DroppedTrimRequiresReopenAndCanRetryRelock) {
    open();
    drop_compensation = true;
    hold_access = true;
    EXPECT_EQ(program(22U), NX_ERROR_IO);
    EXPECT_EQ(bank[smooth_i], 0U);
    EXPECT_EQ(compensation_writes, 1U);
    EXPECT_EQ(nx_rtc_port_read(&smooth, &smooth_ram.snapshot), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd470_smooth_close(&smooth_ram.state), NX_ERROR_IO);
    hold_access = false;
    EXPECT_EQ(nx_gd470_smooth_close(&smooth_ram.state), NX_SUCCESS);
    EXPECT_EQ(rcu[gate_i] & RCU_APB1EN_PMUEN, 0U);
    drop_compensation = false;
    ASSERT_EQ(nx_gd470_smooth_prepare(&smooth_ram.state), NX_SUCCESS);
    EXPECT_EQ(program(22U), NX_SUCCESS);
}

TEST_F(SmoothCalibration, IdenticalTrimRequiresFreshPendingReadback) {
    open();
    ASSERT_EQ(program(22U), NX_SUCCESS);
    hardware();
    bank[stat_i] &= ~static_cast<uint32_t>(RTC_STAT_SCPF);
    drop_compensation = true;
    EXPECT_EQ(program(22U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(bank[smooth_i], 22U);
    EXPECT_EQ(compensation_writes, 2U);
    EXPECT_EQ(nx_rtc_port_read(&smooth, &smooth_ram.snapshot), NX_ERROR_STATE);
    EXPECT_EQ(nx_gd470_smooth_close(&smooth_ram.state), NX_SUCCESS);
}

TEST_F(SmoothCalibration, InvalidTimeBeforeOrDuringUnlockPreventsWrite) {
    open();
    invalid_time = true;
    EXPECT_EQ(program(12U), NX_ERROR_STATE);
    EXPECT_EQ(compensation_writes, 0U);
    EXPECT_EQ(bank[smooth_i], 0U);
    invalid_time = false;
    invalid_time_on_unlock = true;
    EXPECT_EQ(program(12U), NX_ERROR_STATE);
    EXPECT_EQ(compensation_writes, 0U);
    EXPECT_EQ(bank[smooth_i], 0U);
    EXPECT_EQ(pmu[0] & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(rcu[gate_i] & RCU_APB1EN_PMUEN, 0U);
    EXPECT_FALSE(unlocked);
    invalid_time = false;
    ASSERT_EQ(nx_rtc_port_read(&smooth, &smooth_ram.snapshot), NX_SUCCESS);
}

TEST_F(SmoothCalibration, WaitsForTargetVisibilityWithoutRewriting) {
    open();
    compensation_delay_reads = 3U;
    EXPECT_EQ(program(12U, 16U), NX_SUCCESS);
    EXPECT_EQ(bank[smooth_i], RTC_HRFC_CWND16 | 12U);
    EXPECT_EQ(compensation_writes, 1U);
    EXPECT_EQ(compensation_readback_delay, 0U);
    EXPECT_EQ(pmu[0] & PMU_CTL_BKPWEN, 0U);
    EXPECT_FALSE(unlocked);
}

TEST_F(SmoothCalibration, UnlinkedStorageAndForeignClockModesReject) {
    open();
    const auto* mmio =
        reinterpret_cast<const nx_rtc_calibration_t*>(0xa0000000U);
    EXPECT_EQ(nx_rtc_port_calibrate(&smooth, mmio), NX_ERROR_INVALID);
    bank[ctl_i] |= RTC_CTL_REFEN;
    EXPECT_EQ(program(12U), NX_ERROR_STATE);
    EXPECT_EQ(compensation_writes, 0U);
    EXPECT_EQ(rcu[gate_i] & RCU_APB1EN_PMUEN, 0U);
}
#endif
