/**
 * \file            rtc_test.cpp
 * \brief           Exercise retained F403 RTC ownership with modeled MMIO
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */

#include "drivers/rtc/instance.h"
#include "gd32f403_bkp.h"
#include "gd32f403_pmu.h"
#include "gd32f403_rcu.h"
#include "gd32f403_rtc.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include "nexus/io/rtc_aux.h"

#include <array>
#include <gtest/gtest.h>

gd403_rtc_ram_t gd403_rtc_ram{};

namespace {

constexpr uint32_t gates = RCU_APB1EN_PMUEN | RCU_APB1EN_BKPIEN;
constexpr uint32_t source =
    RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB | RCU_BDCTL_RTCEN | RCU_RTCSRC_LXTAL;
constexpr uint32_t flags = RTC_CTL_ALRMIF | RTC_CTL_SCIF;
constexpr uint32_t rtc_control = RTC + 4U;
constexpr uint32_t count_high = RTC + 0x18U, count_low = RTC + 0x1cU;
enum class CounterTransition { Stable, Carry, Discontinuous, LoseSource };
std::array<uint32_t, 0x30000U / sizeof(uint32_t)> words;
alignas(uint32_t) std::array<uint16_t, 0xc0U / sizeof(uint16_t)> backup;
unsigned sync_attempts;
bool can_sync;
bool can_disable_access;
bool unmasked;
nx_time_us_t now, time_step;
CounterTransition transition;
unsigned high_reads, low_reads;

uint32_t& word(uint32_t address) {
    return words.at((address - TIMER_BASE) / sizeof(uint32_t));
}

class F403Rtc : public testing::Test {
  protected:
    void SetUp() override {
        gd403_rtc_ram = {};
        words.fill(0U);
        backup.fill(0U);
        RCU_BDCTL = source;
        RCU_APB1EN = RCU_APB1EN_TIMER1EN;
        RTC_CTL = flags | RTC_CTL_LWOFF | RTC_CTL_RSYNF;
        RTC_CNTH = 0x1234U;
        RTC_CNTL = 0x5678U;
        can_sync = true;
        can_disable_access = true;
        unmasked = true;
        sync_attempts = 0U;
        now = 0U;
        time_step = 1U;
        transition = CounterTransition::Stable;
        high_reads = low_reads = 0U;
    }

    nx_gd403_rtc_t& rtc = gd403_rtc_ram.rtc;
    uint32_t& out = gd403_rtc_ram.output;
    const nx_rtc_port_t port{&nx_gd403_rtc_ops, &rtc};
    const nx_rtc_port_t counter{&nx_gd403_rtc_counter_ops, &rtc};
};
} /* namespace */

extern "C" volatile uint32_t* gd403_rtc_model_reg(uint32_t address) {
    if (address == count_high) {
        ++high_reads;
        if (transition == CounterTransition::Discontinuous)
            ++word(count_high);
        if (transition == CounterTransition::LoseSource && high_reads == 2U)
            RCU_BDCTL &= ~static_cast<uint32_t>(RCU_BDCTL_LXTALSTB);
    } else if (address == count_low) {
        ++low_reads;
        if (transition == CounterTransition::Carry && low_reads == 1U) {
            word(count_high) = (word(count_high) + 1U) & UINT16_MAX;
            word(count_low) = 0U;
        }
    }
    return &word(address);
}

extern "C" volatile uint16_t* gd403_rtc_model_word(uint32_t address) {
    return &backup.at((address - BKP) / sizeof(uint16_t));
}

extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return !unmasked;
}
extern "C" bool nx_gd403_system_ready(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    now += time_step;
    return now;
}

extern "C" void nx_arch_dsb(void) {
    /* RTC_CTL status bits are W0C. Reserved/read-only bits ignore writes. */
    if (RTC_CTL == (RTC_CTL_OVIF | RTC_CTL_ALRMIF | RTC_CTL_SCIF)) {
        EXPECT_NE(PMU_CTL & PMU_CTL_BKPWEN, 0U);
        ++sync_attempts;
        RTC_CTL = flags | RTC_CTL_LWOFF | (can_sync ? RTC_CTL_RSYNF : 0U);
    }
    if (!can_disable_access && sync_attempts != 0U)
        PMU_CTL |= PMU_CTL_BKPWEN;
}

TEST_F(F403Rtc, SynchronizesBeforeReadingAndLeavesRetainedDomainAlone) {
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    EXPECT_EQ(sync_attempts, 1U);
    EXPECT_EQ(RCU_APB1EN & gates, gates);
    EXPECT_EQ(PMU_CTL & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(RTC_CTL & flags, flags);
    EXPECT_EQ(RCU_BDCTL, source);
    EXPECT_EQ(RTC_CNTL, 0x5678U);
    EXPECT_EQ(nx_rtc_port_stop(&port), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER1EN);
    EXPECT_EQ(RCU_BDCTL, source);
}

TEST_F(F403Rtc, ReadsFortyTwoWordsAcrossSplitOffset) {
    BKP_DATA0 = 0x1234U;
    BKP_DATA9 = 0x9abcU;
    BKP_DATA10 = 0xdef0U;
    BKP_DATA41 = 0xfedcU;
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);

    out = 0U;
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 0U, &out), NX_SUCCESS);
    EXPECT_EQ(out, 0x1234U);
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 9U, &out), NX_SUCCESS);
    EXPECT_EQ(out, 0x9abcU);
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 10U, &out), NX_SUCCESS);
    EXPECT_EQ(out, 0xdef0U);
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 41U, &out), NX_SUCCESS);
    EXPECT_EQ(out, 0xfedcU);
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 42U, &out), NX_ERROR_INVALID);
    EXPECT_EQ(out, 0xfedcU);
    EXPECT_EQ(nx_rtc_port_backup_write(&port, 10U, 1U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(BKP_DATA10, 0xdef0U);
}

TEST_F(F403Rtc, StaleSynchronizationCannotOpen) {
    can_sync = false;
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_TIMEOUT);
    EXPECT_EQ(sync_attempts, 1U);
    EXPECT_EQ(RCU_APB1EN & gates, 0U);
    EXPECT_EQ(PMU_CTL & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(RCU_BDCTL, source);
    EXPECT_LT(now, 12001U);
}

TEST_F(F403Rtc, SynchronizationNeedsAFiniteBudgetBeforeTakingTheGates) {
    time_step = 0U;
    now = NX_DEADLINE_NEVER - 12000U;
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_EXHAUSTED);
    EXPECT_EQ(sync_attempts, 0U);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER1EN);
    EXPECT_EQ(rtc.effects, 0U);
    EXPECT_EQ(nx_gd403_rtc_close(&rtc), NX_SUCCESS);

    now = NX_DEADLINE_NEVER;
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_INVALID);
    now = NX_DEADLINE_NEVER - 12001U;
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    EXPECT_EQ(sync_attempts, 1U);
    EXPECT_EQ(nx_gd403_rtc_close(&rtc), NX_SUCCESS);
}

TEST_F(F403Rtc, BackedUpOscillatorAndGateOwnersAreCheckedBeforeWriting) {
    RCU_BDCTL &= ~static_cast<uint32_t>(RCU_BDCTL_RTCEN);
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_STATE);
    EXPECT_EQ(sync_attempts, 0U);
    EXPECT_EQ(RCU_APB1EN & gates, 0U);
    RCU_BDCTL = source;
    RCU_APB1EN |= RCU_APB1EN_PMUEN;
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN & gates, RCU_APB1EN_PMUEN);
}

TEST_F(F403Rtc, AStuckWriteGateCanBeClosedByTheSameOwner) {
    can_disable_access = false;
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_IO);
    EXPECT_EQ(RCU_APB1EN & gates, gates);
    EXPECT_NE(PMU_CTL & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(nx_gd403_rtc_close(&rtc), NX_ERROR_IO);
    can_disable_access = true;
    EXPECT_EQ(nx_gd403_rtc_close(&rtc), NX_SUCCESS);
    EXPECT_EQ(PMU_CTL & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(RCU_APB1EN & gates, 0U);
}

TEST_F(F403Rtc, RejectsMaskedThreadsAndDiscardsNoOutputOnClockLoss) {
    unmasked = false;
    EXPECT_EQ(nx_gd403_rtc_prepare(&rtc), NX_ERROR_CONTEXT);
    EXPECT_EQ(RCU_APB1EN & gates, 0U);
    unmasked = true;
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    RCU_BDCTL &= ~static_cast<uint32_t>(RCU_BDCTL_LXTALSTB);
    out = 0xaabbccddU;
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 0U, &out), NX_ERROR_IO);
    EXPECT_EQ(out, 0xaabbccddU);
    EXPECT_EQ(nx_gd403_rtc_close(&rtc), NX_SUCCESS);
}

TEST_F(F403Rtc, MmioDestinationsCannotChangeRetainedState) {
    const uint16_t initial_backup = 0x0ab5U;
    BKP_DATA0 = initial_backup;
    BKP_DATA10 = 0x1234U;
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    const uint32_t control = RTC_CTL;
    const uint32_t backup_gate = PMU_CTL;
    auto* const backup_word =
        reinterpret_cast<uint32_t*>(const_cast<uint16_t*>(&BKP_DATA10));
    for (auto* destination :
         {const_cast<uint32_t*>(&PMU_CTL), const_cast<uint32_t*>(&RCU_BDCTL),
          const_cast<uint32_t*>(&RTC_CTL), backup_word}) {
        EXPECT_EQ(nx_rtc_port_backup_read(&port, 0U, destination),
                  NX_ERROR_INVALID);
    }

    EXPECT_EQ(PMU_CTL, backup_gate);
    EXPECT_EQ(RCU_BDCTL, source);
    EXPECT_EQ(RTC_CTL, control);
    EXPECT_EQ(BKP_DATA10, 0x1234U);
    EXPECT_EQ(nx_rtc_port_backup_read(&port, 0U, &out), NX_SUCCESS);
    EXPECT_EQ(out, initial_backup);
}

TEST_F(F403Rtc, PrepareAndCloseDoNotAcceptPeripheralStorage) {
    auto* alias =
        reinterpret_cast<nx_gd403_rtc_t*>(const_cast<uint32_t*>(&PMU_CTL));
    EXPECT_EQ(nx_gd403_rtc_prepare(alias), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd403_rtc_close(alias), NX_ERROR_INVALID);
    EXPECT_EQ(sync_attempts, 0U);
    EXPECT_EQ(PMU_CTL, 0U);
    EXPECT_EQ(RCU_APB1EN & gates, 0U);
}

TEST_F(F403Rtc, CounterModeIsOptInAndUsesTheRetainedReadOwner) {
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    out = 0xc001cafeU;
    EXPECT_EQ(nx_rtc_port_counter_read(&port, &out), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(out, 0xc001cafeU);
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_SUCCESS);
    EXPECT_EQ(out, 0x12345678U);
    EXPECT_EQ(nx_rtc_port_stop(&counter), NX_SUCCESS);
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_ERROR_STATE);
    EXPECT_EQ(out, 0x12345678U);
}

TEST_F(F403Rtc, CoherentCounterRetriesAcrossLowHalfCarryAndFullWrap) {
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    for (const uint32_t high : {0x1234U, 0xffffU}) {
        word(count_high) = high;
        word(count_low) = 0xffffU;
        high_reads = low_reads = 0U;
        transition = CounterTransition::Carry;
        EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_SUCCESS);
        EXPECT_EQ(out, ((high + 1U) & UINT16_MAX) << 16U);
        EXPECT_EQ(high_reads, 4U);
        EXPECT_EQ(low_reads, 2U);
    }
    EXPECT_EQ(RTC_CTL & flags, flags);
}

TEST_F(F403Rtc, SampleIsWithheldOnBudgetOrCoherencyFailure) {
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    out = 0x5185b3f0U;
    high_reads = low_reads = 0U;
    transition = CounterTransition::Discontinuous;
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_ERROR_TIMEOUT);
    EXPECT_EQ(high_reads, 6U);
    EXPECT_EQ(low_reads, 3U);
    EXPECT_EQ(out, 0x5185b3f0U);

    transition = CounterTransition::Stable;
    high_reads = low_reads = 0U;
    time_step = 600U;
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_ERROR_TIMEOUT);
    EXPECT_EQ(low_reads, 1U);
    EXPECT_EQ(out, 0x5185b3f0U);

    time_step = 0U;
    now = NX_DEADLINE_NEVER - 1000U;
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_ERROR_TIMEOUT);
    EXPECT_EQ(low_reads, 1U);
    EXPECT_EQ(out, 0x5185b3f0U);
}

TEST_F(F403Rtc, CounterRejectsMmioMaskedThreadAndLossDuringSample) {
    ASSERT_EQ(nx_gd403_rtc_prepare(&rtc), NX_SUCCESS);
    out = 0x30491de1U;
    EXPECT_EQ(
        nx_rtc_port_counter_read(&counter, const_cast<uint32_t*>(&PMU_CTL)),
        NX_ERROR_INVALID);
    EXPECT_EQ(PMU_CTL & PMU_CTL_BKPWEN, 0U);
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, nullptr), NX_ERROR_INVALID);
    unmasked = false;
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_ERROR_CONTEXT);
    unmasked = true;
    transition = CounterTransition::LoseSource;
    high_reads = low_reads = 0U;
    EXPECT_EQ(nx_rtc_port_counter_read(&counter, &out), NX_ERROR_IO);
    EXPECT_EQ(out, 0x30491de1U);
    EXPECT_EQ(nx_rtc_port_stop(&counter), NX_SUCCESS);
}
