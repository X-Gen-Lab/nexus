/**
 * \file            system_test.cpp
 * \brief           Exercise the production F403 timer with modeled MMIO/NVIC
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f403_fmc.h"
#include "gd32f403_pmu.h"
#include "gd32f403_rcu.h"
#include "gd32f403_timer.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include "nexus/io/watchdog.h"
#include "system.h"
}
#include <array>
#include <gtest/gtest.h>

extern "C" const uint32_t __gVectors[] = {0U, 0U};
SCB_Type gd403_scb{};
uint32_t gd403_enabled, gd403_pending, gd403_active, gd403_priority;
namespace {
uint32_t mask;
std::array<uint32_t, 0x30000U / sizeof(uint32_t)> registers;
#ifdef NX_GD403_PLL168
enum class ClockFailure {
    None,
    Crystal,
    AuxiliaryPll,
    MainPll,
    HighDrive,
    StaleDrive,
    PllSelect,
    IrcSelect,
    IrcReadback
};
ClockFailure clock_failure;
bool unsafe_release, unsafe_switch;
std::vector<uint32_t> downshift;
#endif
class F403Timer : public testing::Test {
  protected:
    void SetUp() override {
        registers.fill(0U);
        gd403_enabled = gd403_pending = gd403_active = mask = 0U;
        gd403_priority = 7U;
        RCU_CTL = RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB;
        TIMER_CAR(TIMER1) = UINT16_MAX;
#ifdef NX_GD403_PLL168
        PMU_CTL = PMU_LDOVS_HIGH;
        clock_failure = ClockFailure::None;
        unsafe_release = unsafe_switch = false;
        downshift.clear();
#endif
    }
    void TearDown() override {
        gd403_active = 0U;
        mask = 0U;
#ifdef NX_GD403_PLL168
        clock_failure = ClockFailure::None;
#endif
        EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
    }
};
} /* namespace */

extern "C" volatile uint32_t* gd403_model_reg(uint32_t address) {
    return &registers.at((address - TIMER_BASE) / sizeof(uint32_t));
}

TEST_F(F403Timer, ResetSelectsTheLinkedVectorAndEnablesFpu) {
    gd403_scb.CPACR = 1U;
    gd403_scb.VTOR = 0U;
    SystemInit();
    EXPECT_EQ(gd403_scb.CPACR, 0x00f00001U);
    EXPECT_EQ(gd403_scb.VTOR,
              static_cast<uint32_t>(reinterpret_cast<uintptr_t>(__gVectors)));
    EXPECT_EQ(RCU_APB1EN, 0U);
}

TEST_F(F403Timer, ResetCausesAreLatchedBeforeAnyConsumerCanClearTheFlags) {
    const uint32_t all = RCU_RSTSCK_EPRSTF | RCU_RSTSCK_PORRSTF |
                         RCU_RSTSCK_SWRSTF | RCU_RSTSCK_FWDGTRSTF |
                         RCU_RSTSCK_WWDGTRSTF | RCU_RSTSCK_LPRSTF;
    RCU_RSTSCK = all | RCU_RSTSCK_IRC40KEN;
    SystemInit();
    EXPECT_EQ(RCU_RSTSCK, all | RCU_RSTSCK_IRC40KEN);
    RCU_RSTSCK = 0U;
    EXPECT_EQ(nx_reset_cause(), NX_RESET_PIN | NX_RESET_POWER_ON |
                                    NX_RESET_SOFTWARE | NX_RESET_IWDG |
                                    NX_RESET_WWDG | NX_RESET_LOW_POWER);
    SystemInit();
    EXPECT_EQ(nx_reset_cause(), 0U);
    const std::array<std::array<uint32_t, 2>, 6> sources{{
        {RCU_RSTSCK_EPRSTF, NX_RESET_PIN},
        {RCU_RSTSCK_PORRSTF, NX_RESET_POWER_ON},
        {RCU_RSTSCK_SWRSTF, NX_RESET_SOFTWARE},
        {RCU_RSTSCK_FWDGTRSTF, NX_RESET_IWDG},
        {RCU_RSTSCK_WWDGTRSTF, NX_RESET_WWDG},
        {RCU_RSTSCK_LPRSTF, NX_RESET_LOW_POWER},
    }};
    for (const auto& source : sources) {
        RCU_RSTSCK = source[0];
        SystemInit();
        EXPECT_EQ(nx_reset_cause(), source[1]);
    }
}

TEST_F(F403Timer, ForeignPrescalerAndPendingIrqKeepTheirOwner) {
    TIMER_PSC(TIMER1) = 31U;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(TIMER_PSC(TIMER1), 31U);
    TIMER_PSC(TIMER1) = 0U;
    gd403_pending = 1U;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(gd403_pending, 1U);
    EXPECT_EQ(gd403_priority, 7U);
}

TEST_F(F403Timer, NonResetClockRejectsBeforeGateWrite) {
    RCU_CFG0 = RCU_CFG0_APB1PSC;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
}

TEST_F(F403Timer, AdmissionPreservesTheCallingInterruptMask) {
    mask = 1U;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_CONTEXT);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
    EXPECT_EQ(mask, 1U);
}

#ifdef NX_GD403_PLL168
TEST_F(F403Timer, SelectedPllUsesOneMicrosecondTicksAndRestoresClock) {
    RCU_AHBEN = RCU_AHBEN_SRAMSPEN | RCU_AHBEN_FMCSPEN;
    const uint32_t original_pmu = PMU_LDOVS_MID | PMU_CTL_LVDEN;
    PMU_CTL = original_pmu;
    ASSERT_EQ(nx_gd403_system_start().primary, NX_SUCCESS);
    EXPECT_EQ(SystemCoreClock, UINT32_C(168000000));
    EXPECT_EQ(TIMER_PSC(TIMER1), 167U);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_SCSS, RCU_SCSS_PLL);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_APB1PSC, RCU_APB1_CKAHB_DIV2);
    TIMER_CNT(TIMER1) = 13U;
    EXPECT_EQ(nx_time_now_us(), 13U);
    EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
    EXPECT_EQ(SystemCoreClock, IRC8M_VALUE);
    EXPECT_EQ(RCU_CTL, RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB);
    EXPECT_EQ(RCU_CFG0, 0U);
    EXPECT_EQ(RCU_CFG1, 0U);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(RCU_AHBEN, RCU_AHBEN_SRAMSPEN | RCU_AHBEN_FMCSPEN);
    EXPECT_EQ(PMU_CTL, original_pmu);
    EXPECT_FALSE(unsafe_release);
    EXPECT_EQ(downshift,
              (std::vector<uint32_t>{RCU_AHB_CKSYS_DIV2, RCU_AHB_CKSYS_DIV4,
                                     RCU_AHB_CKSYS_DIV8, RCU_AHB_CKSYS_DIV16}));
}

TEST_F(F403Timer, ExternalClockConsumersRejectTheColdProfile) {
    RCU_APB1EN = RCU_APB1EN_SPI1EN;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_SPI1EN);
    RCU_APB1EN = 0U;
    RCU_BDCTL = RCU_BDCTL_RTCEN | RCU_RTCSRC_HXTAL_DIV_128;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_CTL, RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB);
}

TEST_F(F403Timer, StaleDriveStatusCannotAuthorizeTheClockSwitch) {
    clock_failure = ClockFailure::StaleDrive;
    const auto result = nx_gd403_system_start();
    EXPECT_NE(result.primary, NX_SUCCESS);
    EXPECT_EQ(result.cleanup, NX_SUCCESS);
    EXPECT_EQ(result.remaining_effects, 0U);
    EXPECT_FALSE(unsafe_switch);
}

TEST_F(F403Timer, DependentPll2RetainsTheManagedOscillator) {
    ASSERT_EQ(nx_gd403_system_start().primary, NX_SUCCESS);
    RCU_CTL |= RCU_CTL_PLL2EN;
    EXPECT_EQ(nx_gd403_system_release(true), NX_ERROR_BUSY);
    EXPECT_NE(RCU_CTL & RCU_CTL_HXTALEN, 0U);
    EXPECT_NE(RCU_CTL & RCU_CTL_PLL2EN, 0U);
    EXPECT_NE(RCU_CFG1, 0U);
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
    RCU_CTL &= ~static_cast<uint32_t>(RCU_CTL_PLL2EN);
    EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
}

TEST_F(F403Timer, FailedReadinessUnwindsBeforeTimebaseAdmission) {
    for (const auto phase : {ClockFailure::Crystal, ClockFailure::AuxiliaryPll,
                             ClockFailure::MainPll, ClockFailure::HighDrive,
                             ClockFailure::PllSelect}) {
        clock_failure = phase;
        const auto result = nx_gd403_system_start();
        EXPECT_NE(result.primary, NX_SUCCESS);
        EXPECT_EQ(result.cleanup, NX_SUCCESS);
        EXPECT_EQ(result.remaining_effects, 0U);
        EXPECT_EQ(RCU_APB1EN, 0U);
        EXPECT_EQ(RCU_CTL, RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB);
        EXPECT_EQ(SystemCoreClock, IRC8M_VALUE);
        EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
        EXPECT_FALSE(unsafe_release);
    }
}

TEST_F(F403Timer, FailedIrcReadbackKeepsPllAndVoltageUntilRetry) {
    ASSERT_EQ(nx_gd403_system_start().primary, NX_SUCCESS);
    clock_failure = ClockFailure::IrcSelect;
    EXPECT_NE(nx_gd403_system_release(true), NX_SUCCESS);
    EXPECT_EQ(SystemCoreClock, 10500000U);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_SCSS, RCU_SCSS_PLL);
    EXPECT_NE(RCU_CTL & RCU_CTL_PLLEN, 0U);
    EXPECT_NE(PMU_CTL & PMU_CTL_HDS, 0U);
    EXPECT_NE(RCU_APB1EN & RCU_APB1EN_PMUEN, 0U);
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
    EXPECT_FALSE(unsafe_release);
    clock_failure = ClockFailure::None;
    EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
    EXPECT_EQ(SystemCoreClock, IRC8M_VALUE);
}

TEST_F(F403Timer, IrcSwitchWithoutRequestReadbackPublishesDividedClock) {
    ASSERT_EQ(nx_gd403_system_start().primary, NX_SUCCESS);
    clock_failure = ClockFailure::IrcReadback;
    EXPECT_EQ(nx_gd403_system_release(true), NX_ERROR_IO);
    EXPECT_EQ(RCU_CFG0 & RCU_CFG0_SCSS, RCU_SCSS_IRC8M);
    EXPECT_EQ(SystemCoreClock, 500000U);
    EXPECT_NE(RCU_CTL & RCU_CTL_PLLEN, 0U);
    EXPECT_NE(PMU_CTL & PMU_CTL_HDS, 0U);
    clock_failure = ClockFailure::None;
    EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
}

TEST_F(F403Timer, ForeignOscillatorMappingOrWaitModeRejectsAdmission) {
    RCU_CTL |= RCU_CTL_HXTALBPS;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    RCU_CTL &= ~RCU_CTL_HXTALBPS;
    FMC_WSEN = FMC_WSEN_WSEN;
    EXPECT_EQ(nx_gd403_system_start().primary, NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
}
#endif

TEST_F(F403Timer, SixteenBitWrapAndLateServiceShareOneTime) {
    ASSERT_EQ(nx_gd403_system_start().primary, NX_SUCCESS);
#ifdef NX_GD403_PLL168
    EXPECT_EQ(TIMER_PSC(TIMER1), 167U);
#else
    EXPECT_EQ(TIMER_PSC(TIMER1), 7U);
#endif
    EXPECT_EQ(TIMER_CAR(TIMER1), UINT16_MAX);
    TIMER_CNT(TIMER1) = 65535U;
    EXPECT_EQ(nx_time_now_us(), 65535U);
    TIMER_INTF(TIMER1) = TIMER_INTF_UPIF;
    TIMER_CNT(TIMER1) = 3U;
    EXPECT_EQ(nx_time_now_us(), 65539U);
    TIMER1_IRQHandler();
    EXPECT_EQ(nx_time_now_us(), 65539U);
    EXPECT_EQ(mask, 0U);
    EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
    EXPECT_EQ(nx_time_now_us(), UINT64_MAX);
    EXPECT_EQ(gd403_priority, 7U);
}

TEST_F(F403Timer, ReleaseKeepsGateUntilIrqIsWithdrawn) {
    ASSERT_EQ(nx_gd403_system_start().primary, NX_SUCCESS);
    gd403_active = 1U;
    EXPECT_NE(nx_gd403_system_release(true), NX_SUCCESS);
    EXPECT_NE(RCU_APB1EN & RCU_APB1EN_TIMER1EN, 0U);
    gd403_active = 0U;
    EXPECT_EQ(nx_gd403_system_release(true), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_TIMER1EN, 0U);
}

extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return mask != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t saved{mask};
    mask = 1U;
    return saved;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    mask = saved.value;
}
extern "C" void nx_arch_dsb(void) {
#ifdef NX_GD403_PLL168
    const bool pll = (RCU_CFG0 & RCU_CFG0_SCSS) == RCU_SCSS_PLL;
    const uint32_t divider = RCU_CFG0 & RCU_CFG0_AHBPSC;
    if (pll && divider && (downshift.empty() || downshift.back() != divider)) {
        downshift.push_back(divider);
    }
    if (pll &&
        ((PMU_CTL & PMU_CTL_HDS) == 0U || (RCU_CTL & RCU_CTL_PLLEN) == 0U ||
         (RCU_CFG0 & RCU_CFG0_APB1PSC) != RCU_APB1_CKAHB_DIV2)) {
        unsafe_release = true;
    }
    const auto ready = [](uint32_t enable, uint32_t status,
                          ClockFailure blocker) {
        if ((RCU_CTL & enable) && clock_failure != blocker) {
            RCU_CTL |= status;
        } else {
            RCU_CTL &= ~status;
        }
    };
    ready(RCU_CTL_HXTALEN, RCU_CTL_HXTALSTB, ClockFailure::Crystal);
    ready(RCU_CTL_PLL1EN, RCU_CTL_PLL1STB, ClockFailure::AuxiliaryPll);
    ready(RCU_CTL_PLLEN, RCU_CTL_PLLSTB, ClockFailure::MainPll);
    PMU_CS = (RCU_CTL & RCU_CTL_PLLSTB) ? PMU_CS_LDOVSRF : 0U;
    if ((PMU_CTL & PMU_CTL_HDEN) && clock_failure != ClockFailure::HighDrive) {
        PMU_CS |= PMU_CS_HDRF;
    }
    if (PMU_CTL & PMU_CTL_HDS) {
        PMU_CS |= PMU_CS_HDSRF;
        if (clock_failure == ClockFailure::StaleDrive) {
            PMU_CTL &= ~static_cast<uint32_t>(PMU_CTL_HDS);
        }
    }
    if ((RCU_CFG0 & RCU_CFG0_SCS) == RCU_CKSYSSRC_PLL) {
        if ((PMU_CTL & (PMU_CTL_HDS | PMU_CTL_HDEN | PMU_CTL_LDOVS)) !=
            (PMU_CTL_HDS | PMU_CTL_HDEN | PMU_LDOVS_HIGH)) {
            unsafe_switch = true;
        }
        if (clock_failure != ClockFailure::PllSelect &&
            (RCU_CTL & RCU_CTL_PLLSTB) && (PMU_CS & PMU_CS_HDSRF)) {
            RCU_CFG0 = (RCU_CFG0 & ~static_cast<uint32_t>(RCU_CFG0_SCSS)) |
                       RCU_SCSS_PLL;
        }
    } else if (clock_failure != ClockFailure::IrcSelect) {
        RCU_CFG0 &= ~static_cast<uint32_t>(RCU_CFG0_SCSS);
        if (clock_failure == ClockFailure::IrcReadback && pll) {
            RCU_CFG0 |= RCU_CKSYSSRC_PLL;
        }
    }
#endif
}
extern "C" void nx_arch_isb(void) {
}
