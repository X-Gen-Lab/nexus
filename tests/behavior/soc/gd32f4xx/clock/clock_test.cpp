/**
 * \file            clock_test.cpp
 * \brief           GD32F470 PLL240 clock transition tests
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_fmc.h"
#include "gd32f4xx_pmu.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
enum class Fault {
    None,
    Crystal,
    Pll,
    Ldo,
    Drive,
    DriveSwitch,
    MuxUp,
    MuxDown,
    TimerGate,
    ForeignGate
};
Fault fault;
bool irq;
uint32_t priority;
bool unsafe;
constexpr uint32_t initial_pll = 0x24003010U;
constexpr uint32_t initial_ldo = 0x4000U;
constexpr uint32_t crystal = RCU_CTL_HXTALEN;
constexpr uint32_t pll = RCU_CTL_PLLEN;
constexpr uint32_t drive = PMU_CTL_HDEN | PMU_CTL_HDS;
constexpr uint32_t buses = RCU_APB1_CKAHB_DIV4 | RCU_APB2_CKAHB_DIV2;

void ack(volatile uint32_t& reg, uint32_t bit, bool asserted) {
    if (asserted)
        reg |= bit;
    else
        reg &= ~bit;
}

class Gd32PllClock : public testing::Test {
  protected:
    void* mapping{MAP_FAILED};
    void SetUp() override {
        mapping = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                       PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        ASSERT_NE(mapping, MAP_FAILED);
        fault = Fault::None;
        irq = false;
        priority = 6U;
        unsafe = false;
        RCU_CTL = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB;
        RCU_AHB1EN = RCU_AHB1EN_TCMSRAMEN;
        RCU_PLL = initial_pll;
        PMU_CTL = initial_ldo;
        SystemCoreClock = IRC16M_VALUE;
    }
    void TearDown() override {
        fault = Fault::None;
        EXPECT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
        EXPECT_FALSE(unsafe);
        if (mapping != MAP_FAILED)
            munmap(mapping, 0x30000U);
    }
    void expect_cold() {
        EXPECT_EQ(SystemCoreClock, IRC16M_VALUE);
        EXPECT_EQ(RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_APB1PSC |
                              RCU_CFG0_APB2PSC),
                  0U);
        EXPECT_EQ(RCU_CTL & (crystal | pll), 0U);
        EXPECT_EQ(RCU_APB1EN, 0U);
        EXPECT_EQ(PMU_CTL, initial_ldo);
        EXPECT_EQ(RCU_PLL, initial_pll);
        EXPECT_EQ(priority, 6U);
        EXPECT_FALSE(irq);
    }
};

TEST_F(Gd32PllClock,
       PublishesOnlyAfterDriveMuxAndOneMicrosecondTimerAreProven) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    EXPECT_TRUE(nx_gd32_system_ready());
    EXPECT_EQ(SystemCoreClock, 240000000U);
    EXPECT_EQ(RCU_PLL & RCU_PLL_PLLPSC, 25U);
    EXPECT_EQ((RCU_PLL & RCU_PLL_PLLN) >> 6U, 480U);
    EXPECT_EQ(RCU_PLL & RCU_PLL_PLLP, 0U);
    EXPECT_EQ((RCU_PLL & RCU_PLL_PLLQ) >> 24U, 10U);
    EXPECT_EQ(TIMER_PSC(TIMER1), 119U);
    TIMER_CNT(TIMER1) = 37U;
    EXPECT_EQ(nx_time_now_us(), 37U);
    ASSERT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    expect_cold();
}

TEST_F(Gd32PllClock,
       EveryMissingReadinessAcknowledgementRejectsAndRestoresResetDomain) {
    for (const auto point : {Fault::Crystal, Fault::Pll, Fault::Ldo,
                             Fault::Drive, Fault::DriveSwitch, Fault::MuxUp}) {
        SCOPED_TRACE(static_cast<int>(point));
        fault = point;
        auto result = nx_gd32_system_start();
        EXPECT_EQ(result.primary, NX_ERROR_TIMEOUT);
        EXPECT_EQ(result.cleanup, NX_SUCCESS);
        EXPECT_EQ(result.remaining_effects, 0U);
        EXPECT_FALSE(nx_gd32_system_ready());
        fault = Fault::None;
        ASSERT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
        expect_cold();
    }
}

TEST_F(Gd32PllClock,
       RefusesExistingDividersForeignBusUsersCrystalBypassAndWaitStatePolicy) {
    for (volatile uint32_t* reg :
         {&RCU_CFG1, &RCU_ADDCTL, &RCU_APB1EN, &FMC_WSEN, &RCU_INT}) {
        const uint32_t mask = reg == &RCU_CFG1  ? RCU_CFG1_TIMERSEL
                              : reg == &RCU_INT ? RCU_INT_PLLSTBIE
                                                : 1U;
        *reg = mask;
        EXPECT_EQ(nx_gd32_system_start().primary, NX_ERROR_BUSY);
        EXPECT_EQ(*reg, mask);
        EXPECT_EQ(RCU_CTL & crystal, 0U);
        *reg = 0U;
    }
    RCU_CTL |= RCU_CTL_HXTALBPS;
    EXPECT_EQ(nx_gd32_system_start().primary, NX_ERROR_BUSY);
    EXPECT_NE(RCU_CTL & RCU_CTL_HXTALBPS, 0U);
}

TEST_F(Gd32PllClock, TimerGateFailurePreservesRunningPllUntilTimerRetires) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    fault = Fault::TimerGate;
    EXPECT_EQ(nx_gd32_system_release(true), NX_ERROR_IO);
    EXPECT_EQ(SystemCoreClock, 240000000U);
    EXPECT_EQ(RCU_CTL & (pll | crystal), pll | crystal);
    fault = Fault::None;
    EXPECT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    expect_cold();
}

TEST_F(Gd32PllClock, StuckSourceFallbackRetainsHighDriveAndLivePllForRetry) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    fault = Fault::MuxDown;
    EXPECT_EQ(nx_gd32_system_release(true), NX_ERROR_IO);
    EXPECT_EQ(RCU_CTL & (pll | crystal), pll | crystal);
    EXPECT_EQ(PMU_CTL & drive, drive);
    EXPECT_EQ(SystemCoreClock, 240000000U);
    EXPECT_FALSE(nx_gd32_system_ready());
    EXPECT_NE(nx_gd32_system_start().remaining_effects, 0U);
    fault = Fault::None;
    ASSERT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    expect_cold();
}

TEST_F(Gd32PllClock, ForeignGatedLdoIsUntouchedWhenGateReleaseNeedsRetry) {
    PMU_CTL |= PMU_CTL_LDEN;
    fault = Fault::ForeignGate;
    const auto result = nx_gd32_system_start();
    EXPECT_EQ(result.primary, NX_ERROR_BUSY);
    EXPECT_EQ(result.cleanup, NX_ERROR_IO);
    EXPECT_NE(result.remaining_effects, 0U);
    EXPECT_EQ(PMU_CTL, initial_ldo | PMU_CTL_LDEN);
    fault = Fault::None;
    EXPECT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, 0U);
}

TEST_F(Gd32PllClock,
       SharedClockConsumersJoiningLaterRetainSourcesUntilQuiescent) {
    for (volatile uint32_t* reg : {&RCU_AHB2EN, &RCU_BDCTL, &RCU_CTL}) {
        SCOPED_TRACE(reinterpret_cast<uintptr_t>(reg));
        ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
        const uint32_t mask = reg == &RCU_AHB2EN  ? RCU_AHB2EN_USBFSEN
                              : reg == &RCU_BDCTL ? RCU_RTCSRC_HXTAL_DIV_RTCDIV
                                                  : RCU_CTL_PLLI2SEN;
        *reg |= mask;
        EXPECT_EQ(nx_gd32_system_release(true), NX_ERROR_BUSY);
        EXPECT_EQ(*reg & mask, mask);
        EXPECT_EQ(RCU_CTL & (pll | crystal), pll | crystal);
        EXPECT_EQ(PMU_CTL & drive, drive);
        *reg &= ~mask;
        ASSERT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
        expect_cold();
        /* The native SPL reset strobe has no MMIO side effect in mmap. */
        TIMER_PSC(TIMER1) = 0U;
        TIMER_DMAINTEN(TIMER1) = 0U;
    }
}

TEST_F(Gd32PllClock, ForeignPmuResetBlocksColdEntryAndRelease) {
    RCU_APB1RST |= RCU_APB1RST_PMURST;
    EXPECT_EQ(nx_gd32_system_start().primary, NX_ERROR_BUSY);
    EXPECT_NE(RCU_APB1RST & RCU_APB1RST_PMURST, 0U);
    RCU_APB1RST = 0U;
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    RCU_APB1RST |= RCU_APB1RST_PMURST;
    EXPECT_FALSE(nx_gd32_system_ready());
    EXPECT_EQ(nx_gd32_system_release(true), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_CTL & (pll | crystal), pll | crystal);
    RCU_APB1RST = 0U;
    EXPECT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
}

TEST_F(Gd32PllClock, LostTimerMuxOrPllFeedbackInvalidatesPublishedTime) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    RCU_CFG1 |= RCU_CFG1_TIMERSEL;
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
    RCU_CFG1 = 0U;
    RCU_PLL ^= 1U;
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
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
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {0U};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" void nx_arch_isb(void) {
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type) {
    return irq ? 1U : 0U;
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type) {
    return 0U;
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type) {
    return 0U;
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type) {
    return priority;
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type) {
    irq = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type) {
    irq = false;
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type, uint32_t value) {
    priority = value;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type) {
}

extern "C" void nx_arch_dsb(void) {
    if (fault == Fault::TimerGate)
        RCU_APB1EN |= RCU_APB1EN_TIMER1EN;
    if (fault == Fault::ForeignGate)
        RCU_APB1EN |= RCU_APB1EN_PMUEN;
    ack(RCU_CTL, RCU_CTL_HXTALSTB,
        (RCU_CTL & crystal) && fault != Fault::Crystal);
    ack(RCU_CTL, RCU_CTL_PLLSTB, (RCU_CTL & pll) && fault != Fault::Pll);
    ack(PMU_CS, PMU_CS_LDOVSRF, (RCU_CTL & pll) && fault != Fault::Ldo);
    ack(PMU_CS, PMU_CS_HDRF, (PMU_CTL & PMU_CTL_HDEN) && fault != Fault::Drive);
    ack(PMU_CS, PMU_CS_HDSRF,
        (PMU_CTL & PMU_CTL_HDS) && fault != Fault::DriveSwitch);
    const uint32_t requested = RCU_CFG0 & RCU_CFG0_SCS;
    if (requested == RCU_CKSYSSRC_PLLP && fault != Fault::MuxUp) {
        if ((RCU_CFG0 & (RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC)) != buses ||
            (PMU_CS & (PMU_CS_HDSRF | PMU_CS_HDRF)) !=
                (PMU_CS_HDSRF | PMU_CS_HDRF) ||
            (RCU_CTL & RCU_CTL_PLLSTB) == 0U)
            unsafe = true;
        RCU_CFG0 =
            (RCU_CFG0 & ~static_cast<uint32_t>(RCU_CFG0_SCSS)) | RCU_SCSS_PLLP;
    } else if (requested == RCU_CKSYSSRC_IRC16M && fault != Fault::MuxDown) {
        RCU_CFG0 &= ~static_cast<uint32_t>(RCU_CFG0_SCSS);
    }
    if ((RCU_CFG0 & RCU_CFG0_SCSS) == RCU_SCSS_PLLP &&
        ((RCU_CTL & (crystal | pll)) != (crystal | pll) ||
         (PMU_CTL & drive) != drive))
        unsafe = true;
}
