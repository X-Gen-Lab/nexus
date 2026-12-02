/**
 * \file            system.c
 * \brief           Microsecond time domain on the F403 16-bit TIMER1
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "system.h"
#ifdef NX_GD403_PLL168
#include "clock_168.h"
#endif
#ifdef NX_GD403_GPIO_PORT_MASK
#include "gpio.h"
#endif
#include "gd32f403_timer.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include "nexus/io/watchdog.h"

#ifdef NX_GD403_PLL168
#define TIMER_HZ NX_GD403_PLL168_HZ
#else
#define TIMER_HZ IRC8M_VALUE
#endif
#define TIMER_PRESCALER ((TIMER_HZ / UINT32_C(1000000)) - 1U)
#define WRAP_US         (UINT64_C(1) << 16U)

typedef enum { IDLE, GATE_ONLY, TIMER_OWNED } timer_ownership_t;
static timer_ownership_t s_owner;
static uint32_t s_irq_priority;
static uint32_t s_boot_reset_flags;
static volatile bool s_live;
static volatile uint64_t s_epoch;
uint32_t SystemCoreClock = IRC8M_VALUE;
extern const uint32_t __gVectors[];
void _init(void);
void _fini(void);

__attribute__((weak)) void _init(void) {
}

__attribute__((weak)) void _fini(void) {
}

/** \brief The vendor reset entry calls here before constructors or main. */
void SystemInit(void) {
    s_boot_reset_flags = RCU_RSTSCK;
    SCB->CPACR |= UINT32_C(0x00f00000);
    SCB->VTOR = (uint32_t)(uintptr_t)__gVectors;
    nx_arch_dsb();
    nx_arch_isb();
}

/** \brief Report the F403 reset flags sampled before constructors (RM 5.3.10).
 */
uint32_t nx_reset_cause(void) {
    const uint32_t flags = s_boot_reset_flags;
    return ((flags & RCU_RSTSCK_PORRSTF) ? NX_RESET_POWER_ON : 0U) |
           ((flags & RCU_RSTSCK_EPRSTF) ? NX_RESET_PIN : 0U) |
           ((flags & RCU_RSTSCK_SWRSTF) ? NX_RESET_SOFTWARE : 0U) |
           ((flags & RCU_RSTSCK_FWDGTRSTF) ? NX_RESET_IWDG : 0U) |
           ((flags & RCU_RSTSCK_WWDGTRSTF) ? NX_RESET_WWDG : 0U) |
           ((flags & RCU_RSTSCK_LPRSTF) ? NX_RESET_LOW_POWER : 0U);
}

static bool reset_clock(void) {
    const uint32_t internal = RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB;
    const uint32_t other_sources =
        RCU_CTL_HXTALEN | RCU_CTL_PLLEN | RCU_CTL_PLL1EN | RCU_CTL_PLL2EN;
    const uint32_t prescalers =
        RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC;
    return (RCU_CTL & (internal | other_sources)) == internal &&
           (RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | prescalers)) == 0U;
}

/** \brief Clock gating can hide a configured peripheral. Inspect it live. */
static bool timer_at_reset(void) {
    return TIMER_CTL0(TIMER1) == 0U && TIMER_CTL1(TIMER1) == 0U &&
           TIMER_SMCFG(TIMER1) == 0U && TIMER_DMAINTEN(TIMER1) == 0U &&
           TIMER_INTF(TIMER1) == 0U && TIMER_CNT(TIMER1) == 0U &&
           TIMER_PSC(TIMER1) == 0U && TIMER_CAR(TIMER1) == UINT16_MAX &&
           TIMER_CHCTL0(TIMER1) == 0U && TIMER_CHCTL1(TIMER1) == 0U &&
           TIMER_CHCTL2(TIMER1) == 0U && TIMER_CH0CV(TIMER1) == 0U &&
           TIMER_CH1CV(TIMER1) == 0U && TIMER_CH2CV(TIMER1) == 0U &&
           TIMER_CH3CV(TIMER1) == 0U && TIMER_DMACFG(TIMER1) == 0U;
}

bool nx_gd403_system_ready(void) {
#ifdef NX_GD403_PLL168
    const bool clock_ready = s_live && nx_gd403_clock_168_ready();
#else
    const bool clock_ready = s_live && reset_clock();
#endif
    return clock_ready && (RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U &&
           (TIMER_CTL0(TIMER1) & TIMER_CTL0_CEN) != 0U &&
           (TIMER_DMAINTEN(TIMER1) & TIMER_DMAINTEN_UPIE) != 0U &&
           TIMER_PSC(TIMER1) == TIMER_PRESCALER &&
           TIMER_CAR(TIMER1) == UINT16_MAX && NVIC_GetEnableIRQ(TIMER1_IRQn);
}

#ifndef NX_GD403_UART_SELECTED
nx_result_t nx_gd403_resources_acquire(void) {
#ifdef NX_GD403_GPIO_PORT_MASK
    if (!nx_gd403_system_ready())
        return NX_ERROR_STATE;
    return nx_gd403_gpio_banks_acquire();
#else
    return NX_SUCCESS;
#endif
}
nx_result_t nx_gd403_resources_release(void) {
#ifdef NX_GD403_GPIO_PORT_MASK
    return nx_gd403_gpio_banks_release();
#else
    return NX_SUCCESS;
#endif
}
#endif

static nx_result_t timebase_release(void) {
#ifdef NX_GD32_CTC_SELECTED
    if ((RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) != 0U ||
        (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN) != 0U)
        return NX_ERROR_BUSY;
#endif
#ifdef NX_GD403_GPIO_PORT_MASK
    if (nx_gd403_gpio_banks_held())
        return NX_ERROR_BUSY;
#endif
#ifdef NX_GD403_UART_SELECTED
    if (nx_gd403_uart_resources_held())
        return NX_ERROR_BUSY;
#endif
    if (s_owner == IDLE) {
        return NX_SUCCESS;
    }
    if (s_owner == TIMER_OWNED) {
        s_live = false;
        timer_interrupt_disable(TIMER1, TIMER_INT_UP);
        timer_disable(TIMER1);
        timer_interrupt_flag_clear(TIMER1, TIMER_INT_UP);
        NVIC_DisableIRQ(TIMER1_IRQn);
        NVIC_ClearPendingIRQ(TIMER1_IRQn);
        nx_arch_dsb();
        nx_arch_isb();
        if (NVIC_GetActive(TIMER1_IRQn) || NVIC_GetEnableIRQ(TIMER1_IRQn) ||
            NVIC_GetPendingIRQ(TIMER1_IRQn) ||
            (TIMER_CTL0(TIMER1) & TIMER_CTL0_CEN) != 0U ||
            (TIMER_DMAINTEN(TIMER1) & TIMER_DMAINTEN_UPIE) != 0U ||
            (TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U) {
            return NX_ERROR_IO;
        }
        NVIC_SetPriority(TIMER1_IRQn, s_irq_priority);
        if (NVIC_GetPriority(TIMER1_IRQn) != s_irq_priority) {
            return NX_ERROR_IO;
        }
        rcu_periph_reset_enable(RCU_TIMER1RST);
        nx_arch_dsb();
        if ((RCU_APB1RST & RCU_APB1RST_TIMER1RST) == 0U) {
            return NX_ERROR_IO;
        }
        rcu_periph_reset_disable(RCU_TIMER1RST);
        nx_arch_dsb();
        if ((RCU_APB1RST & RCU_APB1RST_TIMER1RST) != 0U) {
            return NX_ERROR_IO;
        }
        s_owner = GATE_ONLY;
    }
    rcu_periph_clock_disable(RCU_TIMER1);
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U) {
        return NX_ERROR_IO;
    }
    s_owner = IDLE;
    return NX_SUCCESS;
}

nx_result_t nx_gd403_system_release(bool started) {
    (void)started;
    nx_result_t result = timebase_release();
#ifdef NX_GD403_PLL168
    if (result == NX_SUCCESS) {
        result = nx_gd403_clock_168_release();
    }
#endif
    return result;
}

static bool system_held(void) {
#ifdef NX_GD403_PLL168
    return s_owner != IDLE || nx_gd403_clock_168_held();
#else
    return s_owner != IDLE;
#endif
}

nx_platform_start_result_t nx_gd403_system_start(void) {
    nx_platform_start_result_t result = {NX_SUCCESS, NX_SUCCESS, 0U};
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        result.primary = NX_ERROR_CONTEXT;
        return result;
    }
    if (system_held()) {
        result.primary = NX_ERROR_BUSY;
        result.remaining_effects = 1U;
        return result;
    }
    if (!reset_clock() || (RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U ||
        (RCU_APB1RST & RCU_APB1RST_TIMER1RST) != 0U ||
        NVIC_GetEnableIRQ(TIMER1_IRQn) || NVIC_GetPendingIRQ(TIMER1_IRQn) ||
        NVIC_GetActive(TIMER1_IRQn)) {
        result.primary = NX_ERROR_BUSY;
        return result;
    }
#ifdef NX_GD403_PLL168
    result.primary = nx_gd403_clock_168_start();
    if (result.primary != NX_SUCCESS) {
        result.cleanup = nx_gd403_clock_168_release();
        result.remaining_effects = system_held() ? 1U : 0U;
        return result;
    }
#endif
    rcu_periph_clock_enable(RCU_TIMER1);
    s_owner = GATE_ONLY;
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_TIMER1EN) == 0U) {
        result.primary = NX_ERROR_IO;
    } else if (!timer_at_reset()) {
        result.primary = NX_ERROR_BUSY;
    } else {
        s_owner = TIMER_OWNED;
        s_irq_priority = NVIC_GetPriority(TIMER1_IRQn);
        timer_parameter_struct parameters;
        timer_struct_para_init(&parameters);
        parameters.prescaler = TIMER_PRESCALER;
        parameters.period = UINT16_MAX;
        timer_init(TIMER1, &parameters);
        timer_interrupt_flag_clear(TIMER1, TIMER_INT_UP);
        timer_interrupt_enable(TIMER1, TIMER_INT_UP);
        s_epoch = 0U;
        NVIC_SetPriority(TIMER1_IRQn, 0U);
        NVIC_ClearPendingIRQ(TIMER1_IRQn);
        NVIC_EnableIRQ(TIMER1_IRQn);
        s_live = true;
        timer_enable(TIMER1);
        nx_arch_dsb();
        nx_arch_isb();
        if (!nx_gd403_system_ready() || NVIC_GetPriority(TIMER1_IRQn) != 0U) {
            result.primary = NX_ERROR_IO;
        }
    }
    if (result.primary != NX_SUCCESS) {
        result.cleanup = nx_gd403_system_release(true);
        result.remaining_effects = system_held() ? 1U : 0U;
    }
    return result;
}

void nx_gd403_flash_account_wraps(uint32_t count) {
    const uint64_t elapsed = WRAP_US * count;
    if (s_epoch > UINT64_MAX - elapsed) {
        s_live = false;
    } else {
        s_epoch += elapsed;
    }
}

void TIMER1_IRQHandler(void) {
    if (s_live &&
        timer_interrupt_flag_get(TIMER1, TIMER_INT_FLAG_UP) != RESET) {
        timer_interrupt_flag_clear(TIMER1, TIMER_INT_FLAG_UP);
        if ((TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U ||
            s_epoch > UINT64_MAX - WRAP_US) {
            s_live = false;
            timer_interrupt_disable(TIMER1, TIMER_INT_UP);
            NVIC_DisableIRQ(TIMER1_IRQn);
        } else {
            s_epoch += WRAP_US;
        }
    }
    nx_arch_dsb();
}

nx_time_us_t nx_time_now_us(void) {
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    uint64_t now = UINT64_MAX;
    if (nx_gd403_system_ready()) {
        uint64_t base = s_epoch;
        uint32_t count = timer_counter_read(TIMER1);
        if ((TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) == 0U) {
            now = base + count;
        } else if (base <= UINT64_MAX - WRAP_US) {
            /* Re-read after observing overflow to avoid mixing two epochs. */
            now = base + WRAP_US + timer_counter_read(TIMER1);
        }
    }
    nx_arch_irq_restore(saved);
    return now;
}
