/**
 * \file            clock_test.cpp
 * \brief           GD32F407 and GD32F470 fixed PLL clock transitions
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
    MuxUpLate,
    MuxDown,
    DividerDown,
    PllDisable,
    PostSwitchUsers,
    TimerGate,
    ForeignGate
};
Fault fault;
bool irq;
uint32_t priority;
bool unsafe;
uint32_t descent_barriers;
bool posted_pll;
#if defined(NX_GD32_PLL168)
constexpr bool step_down = true;
constexpr uint32_t run_hz = 168000000U;
constexpr uint32_t pll_psc = 8U;
constexpr uint32_t pll_n = 336U;
constexpr uint32_t pll_q = 7U;
constexpr uint16_t time_psc = 83U;
#else
constexpr bool step_down = false;
constexpr uint32_t run_hz = 240000000U;
constexpr uint32_t pll_psc = 25U;
constexpr uint32_t pll_n = 480U;
constexpr uint32_t pll_q = 10U;
constexpr uint16_t time_psc = 119U;
#endif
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
        descent_barriers = 0U;
        posted_pll = false;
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
        EXPECT_EQ(RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC |
                              RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC),
                  0U);
        EXPECT_EQ(RCU_CTL & (crystal | pll), 0U);
        EXPECT_EQ(RCU_APB1EN, 0U);
        EXPECT_EQ(PMU_CTL, initial_ldo);
        EXPECT_EQ(RCU_PLL, initial_pll);
        EXPECT_EQ(priority, 6U);
        EXPECT_FALSE(irq);
    }
};

const nx_platform_lifecycle_plan_t clock_plan{
    0U,
    nullptr,
    [] { return NX_SUCCESS; },
    [](size_t) { return NX_ERROR_INVALID; },
    nx_gd32_system_start,
    nx_gd32_resources_acquire,
    nx_gd32_resources_release,
    nx_gd32_system_release,
    [](size_t) {
        return nx_lifecycle_acquisition_t{NX_ERROR_INVALID, false};
    },
    [](size_t) { return NX_ERROR_INVALID; },
    false,
    nullptr,
    nullptr,
    nx_gd32_resources_acquire};

TEST_F(Gd32PllClock, ResumeProvesTheCounterDomainBeforeReturningSharedGates) {
    nx_platform_lifecycle_state_t state{};
    ASSERT_EQ(
        NX_SUCCESS,
        nx_platform_lifecycle_start(&clock_plan, &state, nullptr).primary);
    const struct {
        volatile uint32_t* reg;
        uint32_t bit;
    } changes[] = {{&TIMER_CTL0(TIMER1), TIMER_CTL0_DIR},
                   {&TIMER_SMCFG(TIMER1), TIMER_SMCFG_SMC1},
                   {&RCU_APB1RST, RCU_APB1RST_TIMER1RST},
                   {&priority, 1U}};
    for (const auto& change : changes) {
        SCOPED_TRACE(change.bit);
        ASSERT_EQ(NX_SUCCESS,
                  nx_platform_lifecycle_suspend(&clock_plan, &state, nullptr));
        const uint32_t gates = RCU_AHB1EN;
        const uint32_t saved = *change.reg;
        *change.reg = saved | change.bit;
        EXPECT_FALSE(nx_gd32_system_ready());
        EXPECT_EQ(NX_DEADLINE_NEVER, nx_time_now_us());
        nx_platform_diagnostic_t diagnostic{};
        const auto result =
            nx_platform_lifecycle_resume(&clock_plan, &state, &diagnostic);
        EXPECT_EQ(NX_ERROR_STATE, result.primary);
        EXPECT_EQ(NX_PLATFORM_PHASE_RESOURCES, diagnostic.phase);
        EXPECT_EQ(NX_SUCCESS, result.cleanup);
        EXPECT_NE(0U, result.remaining_effects);
        EXPECT_EQ(gates, RCU_AHB1EN);
        EXPECT_EQ(NX_PLATFORM_SUSPENDED, state.stage);
        EXPECT_FALSE(nx_platform_lifecycle_ready(&state));
        *change.reg = saved;
        EXPECT_EQ(
            NX_SUCCESS,
            nx_platform_lifecycle_resume(&clock_plan, &state, nullptr).primary);
        EXPECT_TRUE(nx_platform_lifecycle_ready(&state));
        EXPECT_NE(0U, RCU_AHB1EN & NX_GD32_GPIO_GATES);
    }
    EXPECT_EQ(NX_SUCCESS,
              nx_platform_lifecycle_stop(&clock_plan, &state, nullptr));
    expect_cold();
}

TEST_F(Gd32PllClock,
       PublishesOnlyAfterDriveMuxAndOneMicrosecondTimerAreProven) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    EXPECT_TRUE(nx_gd32_system_ready());
    EXPECT_EQ(SystemCoreClock, run_hz);
    EXPECT_EQ(RCU_PLL & RCU_PLL_PLLPSC, pll_psc);
    EXPECT_EQ((RCU_PLL & RCU_PLL_PLLN) >> 6U, pll_n);
    EXPECT_EQ(RCU_PLL & RCU_PLL_PLLP, 0U);
    EXPECT_EQ((RCU_PLL & RCU_PLL_PLLQ) >> 24U, pll_q);
    EXPECT_EQ(TIMER_PSC(TIMER1), time_psc);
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
    EXPECT_EQ(SystemCoreClock, run_hz);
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
    EXPECT_EQ(SystemCoreClock, step_down ? run_hz / 2U : run_hz);
    EXPECT_FALSE(nx_gd32_system_ready());
    EXPECT_NE(nx_gd32_system_start().remaining_effects, 0U);
    fault = Fault::None;
    ASSERT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    expect_cold();
}

#if defined(NX_GD32_PLL168)
TEST_F(Gd32PllClock, AbortedPllRequestStillStepsDownBeforeIrc) {
    fault = Fault::MuxUpLate;
    const auto result = nx_gd32_system_start();
    EXPECT_EQ(result.primary, NX_ERROR_TIMEOUT);
    EXPECT_EQ(result.cleanup, NX_SUCCESS);
    EXPECT_EQ(result.remaining_effects, 0U);
    EXPECT_GT(descent_barriers, 20U);
    expect_cold();
}

TEST_F(Gd32PllClock, DividerReadbackFailureKeepsPllDriveAndCannotRequestIrc) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    fault = Fault::DividerDown;
    EXPECT_EQ(nx_gd32_system_release(true), NX_ERROR_IO);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_SCS, RCU_CKSYSSRC_PLLP);
    EXPECT_EQ(SystemCoreClock, run_hz);
    EXPECT_EQ(descent_barriers, 0U);
    EXPECT_EQ(RCU_CTL & (pll | crystal), pll | crystal);
    EXPECT_EQ(PMU_CTL & drive, drive);
    EXPECT_FALSE(nx_gd32_system_ready());
    fault = Fault::None;
    EXPECT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    EXPECT_GT(descent_barriers, 20U);
    expect_cold();
}
#endif

TEST_F(Gd32PllClock, FailedPllDisableKeepsAcknowledgedIrcDividerRate) {
    ASSERT_EQ(nx_gd32_system_start().primary, NX_SUCCESS);
    fault = Fault::PllDisable;
    ASSERT_EQ(nx_gd32_system_release(true), NX_ERROR_IO);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_SCSS, RCU_SCSS_IRC16M);
    EXPECT_EQ(SystemCoreClock, step_down ? IRC16M_VALUE / 2U : IRC16M_VALUE);
    EXPECT_FALSE(nx_gd32_system_ready());
    fault = Fault::None;
    ASSERT_EQ(nx_gd32_system_release(true), NX_SUCCESS);
    expect_cold();
}

TEST_F(Gd32PllClock, PostSwitchFailureKeepsAcknowledgedPllRateUntilRetry) {
    fault = Fault::PostSwitchUsers;
    const auto result = nx_gd32_system_start();
    EXPECT_EQ(result.primary, NX_ERROR_IO);
    EXPECT_EQ(result.cleanup, NX_ERROR_BUSY);
    EXPECT_NE(result.remaining_effects, 0U);
    EXPECT_EQ(SystemCoreClock, run_hz);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_SCSS, RCU_SCSS_PLLP);
    EXPECT_FALSE(nx_gd32_system_ready());
    fault = Fault::None;
    RCU_AHB2EN = 0U;
    FMC_WSEN = 0U;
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

TEST_F(Gd32PllClock, IdleAndReleasedClocksReturnZeroWithoutProvingReadiness) {
    EXPECT_FALSE(nx_gd32_system_ready());
    EXPECT_EQ(0U, nx_time_now_us());
    ASSERT_EQ(NX_SUCCESS, nx_gd32_system_start().primary);
    TIMER_CNT(TIMER1) = 123U;
    EXPECT_EQ(123U, nx_time_now_us());
    ASSERT_EQ(NX_SUCCESS, nx_gd32_system_release(true));
    EXPECT_FALSE(nx_gd32_system_ready());
    EXPECT_EQ(0U, nx_time_now_us());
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
    if (fault == Fault::PostSwitchUsers &&
        (RCU_CFG0 & RCU_CFG0_SCSS) == RCU_SCSS_PLLP) {
        RCU_AHB2EN |= RCU_AHB2EN_USBFSEN;
        FMC_WSEN |= FMC_WSEN_WSEN;
    }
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
    ack(RCU_CTL, RCU_CTL_PLLSTB,
        ((RCU_CTL & pll) && fault != Fault::Pll) || fault == Fault::PllDisable);
    ack(PMU_CS, PMU_CS_LDOVSRF, (RCU_CTL & pll) && fault != Fault::Ldo);
    ack(PMU_CS, PMU_CS_HDRF, (PMU_CTL & PMU_CTL_HDEN) && fault != Fault::Drive);
    ack(PMU_CS, PMU_CS_HDSRF,
        (PMU_CTL & PMU_CTL_HDS) && fault != Fault::DriveSwitch);
    const uint32_t requested = RCU_CFG0 & RCU_CFG0_SCS;
    if (fault == Fault::MuxUpLate) {
        if (requested == RCU_CKSYSSRC_PLLP) {
            posted_pll = true;
        } else if (posted_pll) {
            /* A posted switch can become visible during cleanup. */
            RCU_CFG0 = (RCU_CFG0 & ~static_cast<uint32_t>(RCU_CFG0_SCSS)) |
                       RCU_SCSS_PLLP;
            posted_pll = false;
        }
    }
    if (step_down &&
        ((RCU_CFG0 & RCU_CFG0_SCSS) == RCU_SCSS_PLLP || posted_pll)) {
        if (fault == Fault::DividerDown)
            RCU_CFG0 &= ~static_cast<uint32_t>(RCU_CFG0_AHBPSC);
        const bool divided = (RCU_CFG0 & RCU_CFG0_AHBPSC) == RCU_AHB_CKSYS_DIV2;
        if (requested == RCU_CKSYSSRC_PLLP && divided)
            ++descent_barriers;
        else if (requested == RCU_CKSYSSRC_IRC16M &&
                 (!divided || descent_barriers <= 20U))
            unsafe = true;
    }
    if (requested == RCU_CKSYSSRC_PLLP && fault != Fault::MuxUp &&
        fault != Fault::MuxUpLate) {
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
