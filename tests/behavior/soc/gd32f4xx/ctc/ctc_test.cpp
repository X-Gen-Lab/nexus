/**
 * \file            ctc_test.cpp
 * \brief           Fresh CTC capture, independent reference and restoration
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#if defined(GD32F403)
#include "gd32f403_ctc.h"
#include "gd32f403_rcu.h"
#else
#include "gd32f4xx_ctc.h"
#include "gd32f4xx_rcu.h"
#endif
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_ctc.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
enum class Input {
    None,
    Good,
    ExpectedOnly,
    WarnAndGood,
    Missing,
    TrimError,
    LateError,
    LostLxtal,
    OscillatorTimeout,
    StuckGate,
    ForeignClock,
    LateBorrow,
    LateTimeout,
    Down,
    BadCapture
};
Input input;
bool live, capturing;
unsigned waits;
nx_time_us_t now;
constexpr uint32_t flag_mask =
    CTC_STAT_CKOKIF | CTC_STAT_CKWARNIF | CTC_STAT_ERRIF | CTC_STAT_EREFIF;
constexpr uint32_t errors =
    CTC_STAT_CKERR | CTC_STAT_REFMISS | CTC_STAT_TRIMERR;
constexpr uint32_t original = UINT32_C(0x2022bb7f);
class Gd32Ctc : public testing::Test {
  protected:
    void* peripheral{MAP_FAILED};
    void* cortex{MAP_FAILED};
    nx_gd32_ctc_capture_t sample{123U, 61U, false};
    void SetUp() override {
        peripheral =
            mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        cortex = mmap(reinterpret_cast<void*>(SCS_BASE), 0x2000U,
                      PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(peripheral, MAP_FAILED);
        ASSERT_NE(cortex, MAP_FAILED);
        live = true;
        capturing = false;
        waits = 0U;
        now = 1U;
        input = Input::None;
        RCU_BDCTL = RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB;
        CTC_CTL0 = 32U << 8U;
        CTC_CTL1 = original;
    }
    void TearDown() override {
        input = Input::None;
        capturing = false;
        EXPECT_EQ(nx_gd32_ctc_stop(), NX_SUCCESS);
        if (peripheral != MAP_FAILED)
            munmap(peripheral, 0x30000U);
        if (cortex != MAP_FAILED)
            munmap(cortex, 0x2000U);
    }
    nx_result_t observe(Input scenario) {
        input = scenario;
        capturing = true;
        waits = 0U;
        const auto result = nx_gd32_ctc_capture(now + 100U, &sample);
        capturing = false;
        return result;
    }
};
TEST_F(Gd32Ctc, RefusesMissingBypassedOrUnstableExternalReference) {
    for (const uint32_t bits :
         {0U, static_cast<uint32_t>(RCU_BDCTL_LXTALEN),
          static_cast<uint32_t>(RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB |
                                RCU_BDCTL_LXTALBPS)}) {
        RCU_BDCTL = bits;
        EXPECT_EQ(nx_gd32_ctc_start().primary, NX_ERROR_STATE);
        EXPECT_EQ(RCU_ADDAPB1EN, 0U);
        EXPECT_EQ(RCU_ADDCTL, 0U);
        EXPECT_EQ(RCU_BDCTL, bits);
    }
}
TEST_F(Gd32Ctc, DividesTheActualCrystalAndRestoresForeignTrimAndConfiguration) {
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    EXPECT_EQ(CTC_CTL1 & CTC_CTL1_RLVALUE, 46874U);
    EXPECT_EQ((CTC_CTL1 & CTC_CTL1_CKLIM) >> 16U, 28U);
    EXPECT_EQ(CTC_CTL1 & CTC_CTL1_REFPSC, CTC_REFSOURCE_PSC_DIV32);
    EXPECT_EQ(CTC_CTL1 & CTC_CTL1_REFSEL, CTC_REFSOURCE_LXTAL);
    EXPECT_NE(CTC_CTL0 & CTC_CTL0_AUTOTRIM, 0U);
    EXPECT_EQ(RCU_ADDCTL & RCU_ADDCTL_CK48MSEL, 0U);
    EXPECT_EQ(observe(Input::Good), NX_SUCCESS);
    EXPECT_EQ(sample.capture_cycles, 35U);
    EXPECT_EQ(sample.trim, 31U);
    EXPECT_TRUE(sample.counting_up);
    ASSERT_EQ(observe(Input::Down), NX_SUCCESS);
    EXPECT_FALSE(sample.counting_up);
    ASSERT_EQ(nx_gd32_ctc_stop(), NX_SUCCESS);
    EXPECT_EQ(CTC_CTL1, original);
    EXPECT_EQ(CTC_CTL0, 32U << 8U);
    EXPECT_EQ(RCU_ADDAPB1EN, 0U);
    EXPECT_EQ(RCU_ADDCTL, 0U);
    EXPECT_EQ(RCU_BDCTL, RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB);
}
TEST_F(Gd32Ctc, StaleOkAndExpectedReferenceAreNeverAnExternalComparison) {
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    CTC_STAT = CTC_STAT_CKOKIF;
    EXPECT_EQ(observe(Input::ExpectedOnly), NX_ERROR_TIMEOUT);
    EXPECT_EQ(sample.capture_cycles, 123U);
    EXPECT_EQ(sample.trim, 61U);
}
TEST_F(Gd32Ctc, WarningOverrangeOrLateFaultWinsOverAnOkCapture) {
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    for (auto scenario : {Input::WarnAndGood, Input::Missing, Input::TrimError,
                          Input::LateError, Input::BadCapture}) {
        SCOPED_TRACE(static_cast<unsigned>(scenario));
        EXPECT_EQ(observe(scenario), NX_ERROR_IO);
        EXPECT_EQ(sample.capture_cycles, 123U);
        EXPECT_EQ(sample.trim, 61U);
    }
}
TEST_F(Gd32Ctc, LostLxtalOrForeignClockSubscriberPreventsPublication) {
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    EXPECT_EQ(observe(Input::LostLxtal), NX_ERROR_STATE);
    EXPECT_EQ(sample.capture_cycles, 123U);
    RCU_BDCTL |= RCU_BDCTL_LXTALSTB;
    EXPECT_EQ(observe(Input::ForeignClock), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd32_ctc_stop(), NX_ERROR_BUSY);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
    RCU_ADDCTL &= ~static_cast<uint32_t>(RCU_ADDCTL_CK48MSEL);
}
TEST_F(Gd32Ctc, LateBorrowAndDeadlineExpiryLeaveTheCallerSampleUntouched) {
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    EXPECT_EQ(observe(Input::LateBorrow), NX_ERROR_BUSY);
    EXPECT_EQ(sample.capture_cycles, 123U);
    RCU_ADDCTL &= ~static_cast<uint32_t>(RCU_ADDCTL_CK48MSEL);
    EXPECT_EQ(observe(Input::LateTimeout), NX_ERROR_TIMEOUT);
    EXPECT_EQ(sample.trim, 61U);
}
TEST_F(Gd32Ctc, OscillatorTimeoutWithdrawsClockAndRetainsNoEffect) {
    input = Input::OscillatorTimeout;
    const auto result = nx_gd32_ctc_start();
    EXPECT_EQ(result.primary, NX_ERROR_TIMEOUT);
    EXPECT_EQ(result.cleanup, NX_SUCCESS);
    EXPECT_EQ(result.remaining_effects, 0U);
    EXPECT_EQ(RCU_ADDCTL, 0U);
    EXPECT_EQ(RCU_ADDAPB1EN, 0U);
}
TEST_F(Gd32Ctc, HiddenActiveCounterAndForeignOscillatorAreUntouched) {
    CTC_CTL0 |= CTC_CTL0_CNTEN;
    EXPECT_EQ(nx_gd32_ctc_start().primary, NX_ERROR_BUSY);
    EXPECT_NE(CTC_CTL0 & CTC_CTL0_CNTEN, 0U);
    EXPECT_EQ(RCU_ADDAPB1EN, 0U);
    CTC_CTL0 &= ~static_cast<uint32_t>(CTC_CTL0_CNTEN);
    RCU_ADDCTL = RCU_ADDCTL_IRC48MEN | RCU_ADDCTL_IRC48MSTB;
    EXPECT_EQ(nx_gd32_ctc_start().primary, NX_ERROR_BUSY);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
}
TEST_F(Gd32Ctc, RefusesStartAndStopWithAClockBusSubscriber) {
#if defined(GD32F403)
    auto& gate = RCU_AHBEN;
    constexpr uint32_t usb = RCU_AHBEN_USBFSEN;
#else
    auto& gate = RCU_AHB2EN;
    constexpr uint32_t usb = RCU_AHB2EN_USBFSEN;
#endif
    gate = usb;
    EXPECT_EQ(nx_gd32_ctc_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_ADDCTL, 0U);
    gate = 0U;
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    gate = usb;
    EXPECT_EQ(nx_gd32_ctc_stop(), NX_ERROR_BUSY);
    EXPECT_NE(RCU_ADDCTL & RCU_ADDCTL_IRC48MEN, 0U);
    gate = 0U;
}
TEST_F(Gd32Ctc, FailedGateReleasePreservesReceiptForIdempotentRetry) {
    ASSERT_EQ(nx_gd32_ctc_start().primary, NX_SUCCESS);
    input = Input::StuckGate;
    EXPECT_EQ(nx_gd32_ctc_stop(), NX_ERROR_IO);
    EXPECT_NE(nx_gd32_ctc_start().remaining_effects, 0U);
    input = Input::None;
    EXPECT_EQ(nx_gd32_ctc_stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_ADDAPB1EN, 0U);
}
} /* namespace */
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
#if defined(GD32F403)
extern "C" bool nx_gd403_system_ready(void) {
#else
extern "C" bool nx_gd32_system_ready(void) {
#endif
    return live;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now++;
}
extern "C" void nx_arch_dsb(void) {
    if (input == Input::StuckGate)
        RCU_ADDAPB1EN |= RCU_ADDAPB1EN_CTCEN;
    if ((RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) && input != Input::OscillatorTimeout)
        RCU_ADDCTL |= RCU_ADDCTL_IRC48MSTB;
    else
        RCU_ADDCTL &= ~static_cast<uint32_t>(RCU_ADDCTL_IRC48MSTB);
    if (CTC_INTC) {
        CTC_STAT &= ~(flag_mask | errors);
        CTC_INTC = 0U;
        return;
    }
    if (!capturing)
        return;
    ++waits;
    if (input == Input::ExpectedOnly)
        CTC_STAT = CTC_STAT_EREFIF;
    if (input == Input::LostLxtal)
        RCU_BDCTL &= ~static_cast<uint32_t>(RCU_BDCTL_LXTALSTB);
    if (input == Input::ForeignClock)
        RCU_ADDCTL |= RCU_ADDCTL_CK48MSEL;
    if (input == Input::Good || input == Input::WarnAndGood ||
        input == Input::LateError || input == Input::Down ||
        input == Input::BadCapture || input == Input::LateBorrow ||
        input == Input::LateTimeout) {
        const uint32_t value = input == Input::BadCapture ? 84U : 35U;
        CTC_STAT =
            CTC_STAT_CKOKIF |
            (input == Input::Down ? static_cast<uint32_t>(CTC_STAT_REFDIR)
                                  : 0U) |
            value << 16U;
        CTC_CTL0 = (CTC_CTL0 & ~static_cast<uint32_t>(CTC_CTL0_TRIMVALUE)) |
                   (31U << 8U);
    }
    if (input == Input::WarnAndGood)
        CTC_STAT |= CTC_STAT_CKWARNIF;
    if (input == Input::Missing)
        CTC_STAT = CTC_STAT_ERRIF | CTC_STAT_REFMISS;
    if (input == Input::TrimError)
        CTC_STAT = CTC_STAT_ERRIF | CTC_STAT_TRIMERR;
    if (input == Input::LateBorrow && waits >= 2U)
        RCU_ADDCTL |= RCU_ADDCTL_CK48MSEL;
    if (input == Input::LateTimeout && waits >= 2U)
        now += 100U;
    if (input == Input::LateError && waits >= 2U)
        CTC_STAT |= CTC_STAT_ERRIF | CTC_STAT_CKERR;
}
