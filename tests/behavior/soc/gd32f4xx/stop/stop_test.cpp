/**
 * \file            stop_test.cpp
 * \brief           PA0 Deep-sleep wake and recovery with real GD32 MMIO fields
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f4xx_exti.h"
#include "gd32f4xx_fmc.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_pmu.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"
#include "nexus/components/clock_domain_owner.h"
#include "nexus/core/platform_lifecycle.h"
#include "nexus/soc/gd32f470_stop.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
enum class Fault {
    None,
    StuckIrq,
    Restart,
    Stop,
    ForeignMux,
    LostClock,
    Spurious,
    DroppedWakeEnable,
    PreexistingEdge
};
Fault fault;
uint32_t irqmask, waits, stops, starts;
bool platform_up, exclusive;
nx_clock_domain_t domain{};
constexpr uint32_t timer_irq = UINT32_C(1) << TIMER1_IRQn;
constexpr uint32_t wake_irq = UINT32_C(1) << EXTI0_IRQn;
class Gd32Stop : public testing::Test {
  protected:
    nx_clock_barrier_t barrier{};
    void* peripheral{MAP_FAILED};
    void* cortex{MAP_FAILED};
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
        if (!domain.initialized) {
            ASSERT_EQ(nx_clock_domain_construct(&domain, 1U), NX_SUCCESS);
        }
        fault = Fault::None;
        irqmask = waits = stops = starts = 0U;
        platform_up = true;
        exclusive = false;
        RCU_CTL = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB;
        RCU_APB1EN = RCU_APB1EN_TIMER1EN;
        RCU_AHB1EN = RCU_AHB1EN_TCMSRAMEN;
        NVIC->ISER[0] = timer_irq;
        FMC_OBCTL0 = FMC_OBCTL0_NRST_DPSLP | OB_FWDGT_SW;
    }
    void close() {
        ASSERT_EQ(nx_clock_domain_close(&domain, &barrier), NX_SUCCESS);
    }
    void TearDown() override {
        fault = Fault::None;
        if (barrier.domain) {
            (void)nx_gd32f470_stop_recover(barrier);
            if (domain.closing) {
                EXPECT_EQ(nx_clock_domain_reopen(barrier), NX_SUCCESS);
            }
        }
        if (peripheral != MAP_FAILED)
            munmap(peripheral, 0x30000U);
        if (cortex != MAP_FAILED)
            munmap(cortex, 0x2000U);
    }
};

TEST_F(Gd32Stop, KeyEdgeRunsMaskedAndRestartsAFreshTimerAfterWithdrawal) {
    close();
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.primary, NX_SUCCESS);
    EXPECT_EQ(event.cleanup, NX_SUCCESS);
    EXPECT_TRUE(event.time_retired);
    EXPECT_TRUE(event.wait_issued);
    EXPECT_TRUE(event.wake_pending);
    EXPECT_TRUE(event.run_restored);
    EXPECT_EQ(event.before_us, 2300U);
    EXPECT_EQ(event.after_us, 3U);
    EXPECT_EQ(starts, 1U);
    EXPECT_EQ(waits, 1U);
    EXPECT_EQ(irqmask, 0U);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER1EN);
    EXPECT_EQ(EXTI_INTEN, 0U);
    EXPECT_EQ(EXTI_PD, 0U);
    EXPECT_EQ(nx_gd32f470_stop_enter(barrier).primary, NX_ERROR_STATE);
}

TEST_F(Gd32Stop, OldBorrowRefusesWithoutRetiringDeadlineOrModifyingHardware) {
    nx_clock_lease_t lease{};
    ASSERT_EQ(nx_clock_domain_acquire(&domain, &lease), NX_SUCCESS);
    close();
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.primary, NX_ERROR_BUSY);
    EXPECT_FALSE(event.time_retired);
    EXPECT_EQ(stops, 0U);
    EXPECT_EQ(waits, 0U);
    ASSERT_EQ(nx_clock_domain_release(&domain, &lease), NX_SUCCESS);
}

TEST_F(Gd32Stop,
       ResetFuseWatchdogAndPendingInterruptAreRejectedBeforeShutdown) {
    close();
    for (const uint32_t missing : {static_cast<uint32_t>(FMC_OBCTL0_NRST_DPSLP),
                                   static_cast<uint32_t>(OB_FWDGT_SW)}) {
        FMC_OBCTL0 &= ~missing;
        EXPECT_EQ(nx_gd32f470_stop_enter(barrier).primary, NX_ERROR_BUSY);
        FMC_OBCTL0 |= missing;
    }
    NVIC->ISPR[1] = 2U;
    EXPECT_EQ(nx_gd32f470_stop_enter(barrier).primary, NX_ERROR_BUSY);
    EXPECT_EQ(NVIC->ISPR[1], 2U);
    EXPECT_EQ(stops, 0U);
}

TEST_F(Gd32Stop,
       ForeignHiddenPinMuxRefusesAfterStopWithoutWritingForeignFields) {
    close();
    fault = Fault::ForeignMux;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.primary, NX_ERROR_BUSY);
    EXPECT_EQ(event.cleanup, NX_SUCCESS);
    EXPECT_TRUE(event.time_retired);
    EXPECT_TRUE(event.run_restored);
    EXPECT_EQ(SYSCFG_EXTISS0, 1U);
    EXPECT_EQ(waits, 0U);
}

TEST_F(Gd32Stop, AlreadyPendingWakeSkipsWaitAndConsumesOnlyOwnedEdge) {
    close();
    fault = Fault::PreexistingEdge;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.primary, NX_SUCCESS);
    EXPECT_FALSE(event.wait_issued);
    EXPECT_TRUE(event.wake_pending);
    EXPECT_TRUE(event.run_restored);
    EXPECT_EQ(waits, 0U);
}

TEST_F(Gd32Stop, LostEnableOnFinalScrWriteIsNotReportedAsPendingWake) {
    close();
    fault = Fault::DroppedWakeEnable;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.primary, NX_ERROR_IO);
    EXPECT_FALSE(event.wait_issued);
    EXPECT_FALSE(event.wake_pending);
    EXPECT_TRUE(event.run_restored);
}
TEST_F(Gd32Stop, SpuriousWakeDoesNotInventAKeyEdgeOrElapsedTime) {
    close();
    fault = Fault::Spurious;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_TRUE(event.wait_issued);
    EXPECT_TRUE(event.run_restored);
    EXPECT_FALSE(event.wake_pending);
}

TEST_F(Gd32Stop, StuckNvicRetainsMaskUntilSameBarrierCanWithdrawIt) {
    close();
    fault = Fault::StuckIrq;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.cleanup, NX_ERROR_IO);
    EXPECT_TRUE(event.irq_mask_retained);
    EXPECT_TRUE(event.recovery_required);
    EXPECT_FALSE(event.run_restored);
    EXPECT_EQ(starts, 0U);
    nx_clock_barrier_t wrong = barrier;
    ++wrong.epoch;
    EXPECT_EQ(nx_gd32f470_stop_recover(wrong).primary, NX_ERROR_STATE);
    EXPECT_EQ(irqmask, 1U);
    fault = Fault::None;
    event = nx_gd32f470_stop_recover(barrier);
    EXPECT_TRUE(event.run_restored);
    EXPECT_FALSE(event.recovery_required);
    EXPECT_EQ(irqmask, 0U);
}

TEST_F(Gd32Stop, RestartFailureLeavesAllWakeHardwareJoinedAndCanRetry) {
    close();
    fault = Fault::Restart;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.cleanup, NX_ERROR_IO);
    EXPECT_TRUE(event.recovery_required);
    EXPECT_FALSE(event.irq_mask_retained);
    EXPECT_EQ(EXTI_INTEN, 0U);
    EXPECT_EQ(RCU_APB1EN, 0U);
    fault = Fault::None;
    EXPECT_TRUE(nx_gd32f470_stop_recover(barrier).run_restored);
}
TEST_F(Gd32Stop, PartialPlatformStopMustFinishBeforeFreshTimeIsPublished) {
    close();
    fault = Fault::Stop;
    auto event = nx_gd32f470_stop_enter(barrier);
    EXPECT_EQ(event.primary, NX_ERROR_IO);
    EXPECT_TRUE(event.recovery_required);
    EXPECT_FALSE(event.wait_issued);
    fault = Fault::None;
    event = nx_gd32f470_stop_recover(barrier);
    EXPECT_TRUE(event.time_retired);
    EXPECT_TRUE(event.run_restored);
    EXPECT_EQ(waits, 0U);
}
} /* namespace */

extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" uint32_t nx_arch_exception_number(void) {
    return 0U;
}
extern "C" nx_arch_irq_masks_t nx_arch_irq_masks(void) {
    return {irqmask, 0U, 0U};
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{irqmask};
    irqmask = 1U;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t state) {
    irqmask = state.value;
}
extern "C" void nx_arch_isb(void) {
}
extern "C" void nx_test_gd32_stop_irq_disable(IRQn_Type irq) {
    NVIC->ICER[static_cast<unsigned>(irq) / 32U] =
        UINT32_C(1) << (static_cast<unsigned>(irq) % 32U);
}
extern "C" void nx_arch_dsb(void) {
    if (fault == Fault::DroppedWakeEnable && (SCB->SCR & SCB_SCR_SLEEPDEEP_Msk))
        NVIC->ISER[0] &= ~wake_irq;
    if (fault == Fault::ForeignMux && (RCU_APB2EN & RCU_APB2EN_SYSCFGEN))
        SYSCFG_EXTISS0 = 1U;
    if (fault == Fault::PreexistingEdge && (SCB->SCR & SCB_SCR_SLEEPDEEP_Msk) &&
        EXTI_INTEN)
        EXTI_PD = 1U;
    if (NVIC->ICER[0] && fault != Fault::StuckIrq) {
        NVIC->ISER[0] &= ~NVIC->ICER[0];
        NVIC->ICER[0] = 0U;
    }
    if (NVIC->ICPR[0]) {
        NVIC->ISPR[0] &= ~NVIC->ICPR[0];
        NVIC->ICPR[0] = 0U;
        EXTI_PD = 0U;
    }
}
extern "C" void nx_test_gd32_stop_wfi(void) {
    EXPECT_EQ(irqmask, 1U);
    EXPECT_EQ(NVIC->ISER[0], wake_irq);
    EXPECT_NE(SCB->SCR & SCB_SCR_SLEEPDEEP_Msk, 0U);
    EXPECT_EQ(EXTI_INTEN, 1U);
    EXPECT_EQ(EXTI_RTEN, 1U);
    EXPECT_EQ(EXTI_FTEN, 0U);
    EXPECT_FALSE(platform_up);
    ++waits;
    if (fault != Fault::Spurious) {
        EXTI_PD = 1U;
        NVIC->ISPR[0] = wake_irq;
    }
}
extern "C" nx_result_t nx_platform_stop(void) {
    ++stops;
    if (fault == Fault::Stop)
        return NX_ERROR_IO;
    RCU_APB1EN = 0U;
    NVIC->ISER[0] = 0U;
    platform_up = false;
    exclusive = true;
    return NX_SUCCESS;
}
extern "C" nx_platform_start_result_t nx_platform_start(void) {
    ++starts;
    EXPECT_TRUE(exclusive);
    EXPECT_EQ(irqmask, 0U);
    EXPECT_EQ(NVIC->ISER[0], 0U);
    EXPECT_EQ(EXTI_INTEN, 0U);
    EXPECT_EQ(SCB->SCR & SCB_SCR_SLEEPDEEP_Msk, 0U);
    if (fault == Fault::Restart)
        return {NX_ERROR_IO, NX_SUCCESS, 0U};
    platform_up = true;
    RCU_APB1EN = RCU_APB1EN_TIMER1EN;
    NVIC->ISER[0] = timer_irq;
    return {NX_SUCCESS, NX_SUCCESS, 0U};
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return platform_up ? (starts ? 3U : 2300U) : UINT64_MAX;
}
