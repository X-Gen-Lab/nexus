/**
 * \file            stop.c
 * \brief           GD32403Z-EVAL K2 falling-edge Deep-sleep transaction
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f403_dbg.h"
#include "gd32f403_exti.h"
#include "gd32f403_fmc.h"
#include "gd32f403_gpio.h"
#include "gd32f403_pmu.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32f403_stop.h"
#include "nexus_bindings.h"

#ifndef NX_GD403_STOP_WAIT
#define NX_GD403_STOP_WAIT() __WFI()
#endif

#define KEY_LINE   UINT32_C(1)
#define CORE_SLEEP (SCB_SCR_SLEEPONEXIT_Msk | SCB_SCR_SLEEPDEEP_Msk)
/* FMC_OBSTAT.USER occupies bits 9:2 on the F403. */
#define REQUIRED_OPTIONS ((uint32_t)(OB_DEEPSLEEP_NRST | OB_FWDGT_SW) << 2U)

enum stop_step { IDLE, STOPPING, PLATFORM_OFF, GATES, ARMED, RESTART };
static struct {
    enum stop_step step;
    nx_clock_barrier_t barrier;
    nx_gd32f403_stop_result_t result;
    nx_arch_irq_state_t mask;
    bool masked;
    bool deep;
} s;

static bool checked(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | value;
    nx_arch_dsb();
    return (*reg & mask) == value;
}

static bool thread(void) {
    nx_arch_irq_masks_t masks = nx_arch_irq_masks();
    return nx_arch_is_privileged() && nx_arch_exception_number() == 0U &&
           masks.primask == (s.masked ? 1U : 0U) && masks.basepri == 0U &&
           masks.faultmask == 0U;
}

static bool pending_core(void) {
    return (SCB->ICSR & (SCB_ICSR_NMIPENDSET_Msk | SCB_ICSR_PENDSVSET_Msk |
                         SCB_ICSR_PENDSTSET_Msk)) != 0U ||
           (SCB->SHCSR &
            (SCB_SHCSR_USGFAULTPENDED_Msk | SCB_SHCSR_MEMFAULTPENDED_Msk |
             SCB_SHCSR_BUSFAULTPENDED_Msk | SCB_SHCSR_SVCALLPENDED_Msk)) != 0U;
}

static bool vectors_idle(uint32_t allowed0) {
    for (unsigned bank = 0U; bank < 3U; ++bank) {
        if (NVIC->IABR[bank] || NVIC->ISPR[bank] ||
            NVIC->ISER[bank] != (bank == 0U ? allowed0 : 0U))
            return false;
    }
    return !pending_core();
}

/* Hardware watchdog, option-byte reset in Deep-sleep, active clocks or an
 * unrelated EXTI owner exclude this cold-only transition. */
static bool cold(uint32_t timer_gate) {
    const uint32_t fast = RCU_CTL_HXTALEN | RCU_CTL_CKMEN | RCU_CTL_PLLEN |
                          RCU_CTL_PLL1EN | RCU_CTL_PLL2EN;
    const uint32_t irc = RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB;
    const uint32_t sleep_gates = RCU_AHBEN_SRAMSPEN | RCU_AHBEN_FMCSPEN;
    return (FMC_OBSTAT & (REQUIRED_OPTIONS | FMC_OBSTAT_OBERR)) ==
               REQUIRED_OPTIONS &&
           (DBG_CTL0 & DBG_CTL0_DSLP_HOLD) == 0U &&
           (RCU_CTL & (irc | fast)) == irc &&
           (RCU_CFG0 &
            (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC |
             RCU_CFG0_APB2PSC | RCU_CFG0_CKOUT0SEL)) == 0U &&
           (RCU_RSTSCK & (RCU_RSTSCK_IRC40KEN | RCU_RSTSCK_IRC40KSTB)) == 0U &&
           (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) == 0U &&
           (RCU_BDCTL & (RCU_BDCTL_RTCEN | RCU_BDCTL_LXTALEN)) == 0U &&
           (RCU_DSV & RCU_DSV_DSLPVS) == 0U &&
           (RCU_AHBEN & ~sleep_gates) == 0U && RCU_APB1EN == timer_gate &&
           RCU_APB2EN == 0U && RCU_ADDAPB1EN == 0U &&
           (RCU_APB1RST & RCU_APB1RST_PMURST) == 0U &&
           (RCU_APB2RST & (RCU_APB2RST_AFRST | RCU_APB2RST_PARST)) == 0U &&
           (SCB->SCR & CORE_SLEEP) == 0U && SysTick->LOAD == 0U &&
           SysTick->VAL == 0U &&
           (SysTick->CTRL & SysTick_CTRL_ENABLE_Msk) == 0U;
}

static bool acquire_gates(void) {
    s.step = GATES;
    return checked(&RCU_APB2EN, RCU_APB2EN_PAEN | RCU_APB2EN_AFEN,
                   RCU_APB2EN_PAEN | RCU_APB2EN_AFEN) &&
           checked(&RCU_APB1EN, RCU_APB1EN_PMUEN, RCU_APB1EN_PMUEN);
}

static bool quiet_key(void) {
    const uint32_t pad_config = GPIO_CTL0_MD0 | GPIO_CTL0_CTL0;
    const uint32_t power = PMU_CTL_STBMOD | PMU_CTL_LDOLP | PMU_CTL_LDEN |
                           PMU_CTL_HDEN | PMU_CTL_HDS | PMU_CTL_LVDEN;
    return (GPIO_CTL0(GPIOA) & pad_config) == GPIO_MODE_IN_FLOATING &&
           (GPIO_ISTAT(GPIOA) & KEY_LINE) != 0U &&
           (AFIO_EXTISS0 & UINT32_C(0x0f)) == 0U && (PMU_CTL & power) == 0U &&
           (PMU_CS & PMU_CS_WUPEN) == 0U && EXTI_INTEN == 0U &&
           EXTI_EVEN == 0U && EXTI_RTEN == 0U && EXTI_FTEN == 0U &&
           EXTI_PD == 0U;
}

/* WFI is executed with PRIMASK set. The pending line wakes the core but
 * cannot enter the application's vector until our receipt has joined it. */
static nx_result_t wait_key(void) {
    if (!cold(0U) || !vectors_idle(0U))
        return NX_ERROR_BUSY;
    if (!acquire_gates())
        return NX_ERROR_IO;
    if (!quiet_key())
        return NX_ERROR_BUSY;
    s.step = ARMED;
    if (!checked(&EXTI_FTEN, KEY_LINE, KEY_LINE) ||
        !checked(&EXTI_INTEN, KEY_LINE, KEY_LINE))
        return NX_ERROR_IO;
    NVIC_EnableIRQ(EXTI0_IRQn);
    nx_arch_dsb();
    if (NVIC_GetEnableIRQ(EXTI0_IRQn) == 0U)
        return NX_ERROR_IO;
    s.deep = true;
    if (!checked(&SCB->SCR, SCB_SCR_SLEEPDEEP_Msk, SCB_SCR_SLEEPDEEP_Msk))
        return NX_ERROR_IO;
    const uint32_t wake_irq = UINT32_C(1) << EXTI0_IRQn;
    if ((NVIC->ISER[0] & wake_irq) == 0U || (EXTI_INTEN & KEY_LINE) == 0U ||
        (EXTI_FTEN & KEY_LINE) == 0U)
        return NX_ERROR_IO;
    for (unsigned bank = 0U; bank < 3U; ++bank) {
        const uint32_t allowed = bank == 0U ? wake_irq : 0U;
        if (NVIC->IABR[bank] || (NVIC->ISER[bank] & ~allowed) ||
            (NVIC->ISPR[bank] & ~allowed))
            return NX_ERROR_BUSY;
    }
    if (pending_core() || (EXTI_PD & ~KEY_LINE))
        return NX_ERROR_BUSY;
    if (NVIC_GetPendingIRQ(EXTI0_IRQn) == 0U && (EXTI_PD & KEY_LINE) == 0U &&
        (GPIO_ISTAT(GPIOA) & KEY_LINE) != 0U) {
        nx_arch_dsb();
        NX_GD403_STOP_WAIT();
        nx_arch_isb();
        s.result.wait_issued = true;
    }
    return NX_SUCCESS;
}

static nx_result_t release_wake(void) {
    if (s.deep && !checked(&SCB->SCR, SCB_SCR_SLEEPDEEP_Msk, 0U))
        return NX_ERROR_IO;
    s.deep = false;
    if (s.step == ARMED) {
        if (!checked(&EXTI_INTEN, KEY_LINE, 0U) ||
            !checked(&EXTI_FTEN, KEY_LINE, 0U))
            return NX_ERROR_IO;
        NVIC_DisableIRQ(EXTI0_IRQn);
        nx_arch_dsb();
        if (NVIC_GetEnableIRQ(EXTI0_IRQn) || NVIC_GetActive(EXTI0_IRQn))
            return NX_ERROR_IO;
        s.result.wake_pending |= (EXTI_PD & KEY_LINE) != 0U;
        if (s.result.wake_pending)
            EXTI_PD = KEY_LINE;
        NVIC_ClearPendingIRQ(EXTI0_IRQn);
        nx_arch_dsb();
        if ((EXTI_PD & KEY_LINE) || NVIC_GetPendingIRQ(EXTI0_IRQn))
            return NX_ERROR_IO;
        s.step = GATES;
    }
    if (s.step == GATES &&
        (!checked(&RCU_APB1EN, RCU_APB1EN_PMUEN, 0U) ||
         !checked(&RCU_APB2EN, RCU_APB2EN_AFEN | RCU_APB2EN_PAEN, 0U)))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}

static nx_gd32f403_stop_result_t finish(void) {
    if (s.step == STOPPING) {
        s.result.cleanup = nx_platform_stop();
        if (s.result.cleanup != NX_SUCCESS)
            goto retained;
        s.step = RESTART;
    }
    if (s.masked) {
        s.result.cleanup = release_wake();
        if (s.result.cleanup != NX_SUCCESS)
            goto retained;
        s.step = RESTART;
        nx_arch_irq_restore(s.mask);
        s.masked = false;
    }
    if (s.step == RESTART) {
        nx_platform_start_result_t run = nx_platform_start();
        s.result.cleanup =
            run.primary != NX_SUCCESS ? run.primary : run.cleanup;
        if (s.result.cleanup != NX_SUCCESS) {
            if (run.remaining_effects != 0U)
                s.step = STOPPING;
            goto retained;
        }
        s.result.after_us = nx_time_now_us();
        s.result.run_restored = s.result.after_us != UINT64_MAX;
        if (!s.result.run_restored) {
            s.step = STOPPING;
            s.result.cleanup = NX_ERROR_IO;
            goto retained;
        }
    }
    s.result.recovery_required = false;
    s.result.irq_mask_retained = false;
    s.step = IDLE;
    return s.result;
retained:
    s.result.recovery_required = true;
    s.result.irq_mask_retained = s.masked;
    return s.result;
}

nx_gd32f403_stop_result_t nx_gd32f403_stop_enter(nx_clock_barrier_t barrier) {
    nx_gd32f403_stop_result_t initial = {.primary = NX_ERROR_BUSY};
    if (s.step != IDLE)
        return initial;
    if (s.result.time_retired && s.barrier.domain == barrier.domain &&
        s.barrier.epoch == barrier.epoch) {
        initial.primary = NX_ERROR_STATE;
        return initial;
    }
    if (!thread()) {
        initial.primary = NX_ERROR_CONTEXT;
        return initial;
    }
    initial.primary = nx_clock_domain_quiescent(barrier);
    if (initial.primary != NX_SUCCESS)
        return initial;
    initial.before_us = nx_time_now_us();
    if (initial.before_us == UINT64_MAX || !cold(RCU_APB1EN_TIMER1EN) ||
        !vectors_idle(UINT32_C(1) << TIMER1_IRQn)) {
        initial.primary = NX_ERROR_BUSY;
        return initial;
    }
    s.barrier = barrier;
    /* From the first stop attempt onward, retire the old deadline domain. */
    initial.time_retired = true;
    s.result = initial;
    s.step = STOPPING;
    s.result.primary = nx_platform_stop();
    if (s.result.primary != NX_SUCCESS) {
        s.result.recovery_required = true;
        return s.result;
    }
    s.step = PLATFORM_OFF;
    s.mask = nx_arch_irq_save();
    s.masked = true;
    s.result.primary = wait_key();
    return finish();
}

nx_gd32f403_stop_result_t nx_gd32f403_stop_recover(nx_clock_barrier_t barrier) {
    nx_gd32f403_stop_result_t invalid = {.primary = NX_ERROR_STATE};
    if (s.step == IDLE || barrier.domain != s.barrier.domain ||
        barrier.epoch != s.barrier.epoch)
        return invalid;
    if (!thread()) {
        invalid.primary = NX_ERROR_CONTEXT;
        return invalid;
    }
    if (nx_clock_domain_quiescent(barrier) != NX_SUCCESS)
        return invalid;
    return finish();
}
