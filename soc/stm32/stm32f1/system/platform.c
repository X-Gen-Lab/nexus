/**
 * \file            platform.c
 * \brief           Cold F1 clock ownership and 16-bit monotonic timebase.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "system/platform.h"
#include "nexus/core/fault.h"
#include "nexus/core/time.h"
#include "nexus/io/watchdog.h"
#include "private/hardware.h"
#include "system/clock_profile.h"
#if defined(NX_STM32F1_RMII_MCO)
#include "drivers/gpio/instance.h"
#if !defined(STM32F107xC) || !defined(NX_STM32F1_CONNECTIVITY_PLL2)
#error "The separate RMII reference uses the exact F107 HSE25 clock profile"
#endif
#endif
#if defined(NX_STM32F1_STOP_OWNER)
#include "system/stop_internal.h"
#endif

#ifndef NX_STM32F1_FLASH_KIB
#define NX_STM32F1_FLASH_KIB() (*(volatile const uint16_t*)FLASHSIZE_BASE)
#endif
#define TIMER_PERIOD_US UINT64_C(65536)

enum {
    TIMER_GATE = 1U,
    TIMER_REGISTERS = 2U,
    TIMER_VECTOR = 4U,
    TIMER_SYNC_POLLS = 64U
};

static uint64_t elapsed_us;
static uint8_t effects;
static uint8_t priority_before;
static bool active;
static uint8_t boot_reset_causes;
static bool reset_captured;

#if defined(NX_STM32F1_STOP_OWNER)
#if !defined(STM32F103xB) || defined(NX_STM32F1_PROFILE_CORE_HZ)
#error "F1 STOP owner requires the exact Cortex-M3 HSI8 software reference"
#endif
static uint64_t time_epoch;
#endif

#if defined(NX_STM32F1_PROFILE_CORE_HZ)
#define TIMER_PRESCALER (NX_STM32F1_PROFILE_CORE_HZ / 1000000U - 1U)
#else
#define TIMER_PRESCALER 7U
#endif

uint32_t SystemCoreClock = 8000000U;

static void capture_reset_cause(void) {
    if (reset_captured)
        return;
    const uint32_t flags = RCC->CSR;
    /* F1 PORRSTF is the combined POR/PDR flag. There is no separate BOR bit. */
    boot_reset_causes =
        (uint8_t)(((flags & RCC_CSR_PORRSTF) ? NX_RESET_POWER_ON : 0U) |
                  ((flags & RCC_CSR_PINRSTF) ? NX_RESET_PIN : 0U) |
                  ((flags & RCC_CSR_SFTRSTF) ? NX_RESET_SOFTWARE : 0U) |
                  ((flags & RCC_CSR_IWDGRSTF) ? NX_RESET_IWDG : 0U) |
                  ((flags & RCC_CSR_WWDGRSTF) ? NX_RESET_WWDG : 0U) |
                  ((flags & RCC_CSR_LPWRRSTF) ? NX_RESET_LOW_POWER : 0U));
    reset_captured = true;
}

uint32_t nx_reset_cause(void) {
    return boot_reset_causes;
}

/** \brief Prove the fixed reset clock without changing foreign sources. */
static bool hsi8_ready(void) {
    const uint32_t clock_sources = RCC->CR;
#if defined(RCC_CR_PLL2ON)
    const uint32_t auxiliary =
        RCC_CR_PLL2ON | RCC_CR_PLL2RDY | RCC_CR_PLL3ON | RCC_CR_PLL3RDY;
    if ((clock_sources & auxiliary) != 0U)
        return false;
#endif
#if defined(RCC_CFGR2_PREDIV1)
    if (RCC->CFGR2 != 0U)
        return false;
#endif
    const uint32_t active_clock = RCC_CR_HSION | RCC_CR_HSIRDY | RCC_CR_HSITRIM;
    const uint32_t hsi8 =
        RCC_CR_HSION | RCC_CR_HSIRDY | (16U << RCC_CR_HSITRIM_Pos);
    const uint32_t foreign_sources = RCC_CR_HSEON | RCC_CR_HSERDY |
                                     RCC_CR_HSEBYP | RCC_CR_CSSON |
                                     RCC_CR_PLLON | RCC_CR_PLLRDY;
    const uint32_t bus_dividers = RCC_CFGR_SW | RCC_CFGR_SWS | RCC_CFGR_HPRE |
                                  RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2;
    /* PM0075 admits half-cycle access only below 8 MHz. Require the
     * selected zero-wait profile without changing an inherited Flash mode. */
#if defined(FLASH_ACR_LATENCY)
    const uint32_t flash_timing = FLASH_ACR_HLFCYA | FLASH_ACR_LATENCY;
#else
    const uint32_t flash_timing = FLASH_ACR_HLFCYA;
#endif
    return (clock_sources & (active_clock | foreign_sources)) == hsi8 &&
           (RCC->CFGR & bus_dividers) == 0U &&
           (FLASH->ACR & flash_timing) == 0U &&
           (FLASH->SR & FLASH_SR_BSY) == 0U;
}

#if defined(NX_STM32F1_PROFILE_CORE_HZ)
enum { CLOCK_CONFIG = 8U, CLOCK_READY_POLLS = 80000U };

#define MAIN_PLL_FIELDS (RCC_CFGR_PLLSRC | RCC_CFGR_PLLXTPRE | RCC_CFGR_PLLMULL)
#if defined(NX_STM32F1_CONNECTIVITY_PLL2)
_Static_assert(NEXUS_CLOCK_PLL48_HZ == 48000000U,
               "The connectivity PLL VCO divided by three supplies 48 MHz");
#define PLL_FIELDS (MAIN_PLL_FIELDS | RCC_CFGR_OTGFSPRE)
#define PLL2_FIELDS                                                            \
    (RCC_CFGR2_PREDIV1 | RCC_CFGR2_PREDIV2 | RCC_CFGR2_PLL2MUL |               \
     RCC_CFGR2_PREDIV1SRC)
#define PLL2_SETTINGS                                                          \
    (RCC_CFGR2_PREDIV1_DIV5 | RCC_CFGR2_PREDIV2_DIV5 | RCC_CFGR2_PLL2MUL8 |    \
     RCC_CFGR2_PREDIV1SRC_PLL2)
#elif defined(STM32F102xB)
_Static_assert(NEXUS_CLOCK_PLL48_HZ == 48000000U,
               "The F102 USB prescaler selects the undivided 48 MHz PLL");
#define PLL_FIELDS (MAIN_PLL_FIELDS | RCC_CFGR_USBPRE)
#else
#define PLL_FIELDS MAIN_PLL_FIELDS
#endif
#define BUS_FIELDS                                                             \
    (RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2 | RCC_CFGR_ADCPRE)

#if defined(STM32F101xB)
#define APB1_HZ       36000000U
#define FLASH_LATENCY 1U
#define RUN_CLOCK_SETTINGS                                                     \
    (RCC_CFGR_PLLSRC | RCC_CFGR_PLLXTPRE_HSE_DIV2 | RCC_CFGR_PLLMULL9 |        \
     RCC_CFGR_ADCPRE_DIV4)
#elif defined(STM32F102xB)
#define APB1_HZ       24000000U
#define FLASH_LATENCY 1U
#define RUN_CLOCK_SETTINGS                                                     \
    (RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL6 | RCC_CFGR_PPRE1_DIV2 |               \
     RCC_CFGR_ADCPRE_DIV4 | RCC_CFGR_USBPRE)
#else
#define APB1_HZ       36000000U
#define FLASH_LATENCY 2U
#define RUN_CLOCK_SETTINGS                                                     \
    (RCC_CFGR_PLLSRC | RCC_CFGR_PLLMULL9 | RCC_CFGR_PPRE1_DIV2 |               \
     RCC_CFGR_ADCPRE_DIV6)
#endif
_Static_assert(NEXUS_CLOCK_APB1_HZ == APB1_HZ &&
                   NEXUS_CLOCK_APB2_HZ == NX_STM32F1_PROFILE_CORE_HZ &&
                   NEXUS_CLOCK_APB1_TIMER_HZ == NX_STM32F1_PROFILE_CORE_HZ &&
                   NEXUS_CLOCK_FLASH_WAIT_STATES == FLASH_LATENCY,
               "Selected STM32F1 bus timing must match the clock owner");

static bool clock_idle(void) {
    uint32_t clock_irqs = RCC_CIR_LSIRDYIE | RCC_CIR_LSERDYIE |
                          RCC_CIR_HSIRDYIE | RCC_CIR_HSERDYIE |
                          RCC_CIR_PLLRDYIE | RCC_CIR_CSSF;
#if defined(NX_STM32F1_CONNECTIVITY_PLL2)
    if (RCC->AHBRSTR != 0U)
        return false;
    clock_irqs |= RCC_CIR_PLL2RDYIE | RCC_CIR_PLL3RDYIE;
#endif
    const uint32_t flash_state = FLASH_ACR_LATENCY | FLASH_ACR_HLFCYA |
                                 FLASH_ACR_PRFTBE | FLASH_ACR_PRFTBS;
    return RCC->AHBENR == (RCC_AHBENR_FLITFEN | RCC_AHBENR_SRAMEN) &&
           RCC->APB1ENR == 0U && RCC->APB2ENR == 0U && RCC->APB1RSTR == 0U &&
           RCC->APB2RSTR == 0U &&
           (RCC->CFGR & (PLL_FIELDS | BUS_FIELDS | RCC_CFGR_MCO)) == 0U &&
           (RCC->CIR & clock_irqs) == 0U &&
           (FLASH->ACR & flash_state) == (FLASH_ACR_PRFTBE | FLASH_ACR_PRFTBS);
}

/** \brief Wait for a hardware acknowledgement before using its clock.
 * \note This bounded iteration budget does not consume a timer epoch.
 */
static bool clock_wait(volatile const uint32_t* reg, uint32_t mask,
                       uint32_t expected) {
    unsigned remaining = CLOCK_READY_POLLS;
    while ((*reg & mask) != expected) {
        if (--remaining == 0U)
            return false;
    }
    return true;
}

#if defined(NX_STM32F1_RMII_MCO)
static nx_stm32f1_pads_t rmii_mco_pad;

_Static_assert(NX_STM32F1_PROFILE_INPUT_HZ / 5U * 10U == 50000000U,
               "PA8 must carry PLL3CLK itself, not its VCO or divide-by-two");

/** \brief DS6014 Table 63 uses the already reviewed PREDIV2 input (/5). */
static nx_result_t start_rmii_mco(void) {
    if (!nx_stm32f1_write_masked(&RCC->CFGR2, RCC_CFGR2_PLL3MUL,
                                 RCC_CFGR2_PLL3MUL10) ||
        !nx_stm32f1_write_masked(&RCC->CR, RCC_CR_PLL3ON, RCC_CR_PLL3ON))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_PLL3RDY, RCC_CR_PLL3RDY))
        return NX_ERROR_TIMEOUT;

    const nx_result_t acquired =
        nx_stm32f1_pads_capture(&rmii_mco_pad, GPIOA, GPIO_IDR_IDR8);
    if (acquired != NX_SUCCESS)
        return acquired;
    if ((rmii_mco_pad.high & (GPIO_CRH_CNF8 | GPIO_CRH_MODE8)) !=
        GPIO_CRH_CNF8_0) {
        /* Return only the gate. The inherited pad was never changed. */
        rmii_mco_pad.captured = false;
        return NX_ERROR_BUSY;
    }
    if (!nx_stm32f1_write_masked(&RCC->CFGR, RCC_CFGR_MCO,
                                 RCC_CFGR_MCO_PLL3CLK))
        return NX_ERROR_IO;
    return nx_stm32f1_pads_apply(&rmii_mco_pad, 0U,
                                 GPIO_CRH_CNF8_1 | GPIO_CRH_MODE8,
                                 rmii_mco_pad.latch);
}

/** \brief Disconnect PA8 and prove it withdrawn before stopping its PLL. */
static nx_result_t stop_rmii_mco(void) {
    const uint32_t selector = RCC->CFGR & RCC_CFGR_MCO;
    if ((selector != 0U && selector != RCC_CFGR_MCO_PLL3CLK) ||
        (RCC->CFGR2 & (RCC_CFGR2_I2S2SRC | RCC_CFGR2_I2S3SRC)) != 0U)
        return NX_ERROR_BUSY;
    if (!nx_stm32f1_write_masked(&RCC->CFGR, RCC_CFGR_MCO, 0U))
        return NX_ERROR_IO;
    const nx_result_t restored = nx_stm32f1_pads_restore(&rmii_mco_pad);
    if (restored != NX_SUCCESS)
        return restored;
    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_PLL3ON, 0U))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_PLL3RDY, 0U))
        return NX_ERROR_TIMEOUT;
    return nx_stm32f1_write_masked(&RCC->CFGR2, RCC_CFGR2_PLL3MUL, 0U)
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
#endif

/** \brief Switch sources only after the dividers and Flash wait states are
 * safe. */
static nx_result_t clock_start(void) {
    effects |= CLOCK_CONFIG;
    /* Select the reviewed HSE input while HSE is off. Keep HSI enabled. */
    const uint32_t bypass = NEXUS_CLOCK_HSE_BYPASS ? RCC_CR_HSEBYP : 0U;
    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_HSEBYP, bypass) ||
        !nx_stm32f1_write_masked(&RCC->CR, RCC_CR_HSEON, RCC_CR_HSEON))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_HSERDY, RCC_CR_HSERDY))
        return NX_ERROR_TIMEOUT;

    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_CSSON, RCC_CR_CSSON) ||
        !nx_stm32f1_write_masked(&FLASH->ACR, FLASH_ACR_LATENCY,
                                 FLASH_LATENCY) ||
        !nx_stm32f1_write_masked(&RCC->CFGR, PLL_FIELDS | BUS_FIELDS,
                                 RUN_CLOCK_SETTINGS))
        return NX_ERROR_IO;
#if defined(NX_STM32F1_CONNECTIVITY_PLL2)
    if (!nx_stm32f1_write_masked(&RCC->CFGR2, PLL2_FIELDS, PLL2_SETTINGS) ||
        !nx_stm32f1_write_masked(&RCC->CR, RCC_CR_PLL2ON, RCC_CR_PLL2ON))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_PLL2RDY, RCC_CR_PLL2RDY))
        return NX_ERROR_TIMEOUT;
#endif
    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_PLLON, RCC_CR_PLLON))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY))
        return NX_ERROR_TIMEOUT;
    if (!nx_stm32f1_write_masked(&RCC->CFGR, RCC_CFGR_SW, RCC_CFGR_SW_PLL))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_PLL))
        return NX_ERROR_TIMEOUT;
    nx_arch_isb();
    SystemCoreClock = NX_STM32F1_PROFILE_CORE_HZ;
#if defined(NX_STM32F1_RMII_MCO)
    return start_rmii_mco();
#else
    return NX_SUCCESS;
#endif
}

/** \brief Restore the proven HSI clock before retiring the high-speed path. */
static nx_result_t clock_stop(void) {
#if defined(STM32F102xB)
    /* RM0008 forbids clearing USBPRE while USB retains its clock. */
    if ((RCC->APB1ENR & RCC_APB1ENR_USBEN) != 0U)
        return NX_ERROR_BUSY;
#endif
#if defined(NX_STM32F1_CONNECTIVITY_PLL2)
#if defined(NX_STM32F1_RMII_MCO)
    if (RCC->AHBENR != (RCC_AHBENR_FLITFEN | RCC_AHBENR_SRAMEN) ||
        RCC->AHBRSTR != 0U)
        return NX_ERROR_BUSY;
    const nx_result_t disconnected = stop_rmii_mco();
    if (disconnected != NX_SUCCESS)
        return disconnected;
#else
    if (RCC->AHBENR != (RCC_AHBENR_FLITFEN | RCC_AHBENR_SRAMEN) ||
        RCC->AHBRSTR != 0U ||
        (RCC->CR & (RCC_CR_PLL3ON | RCC_CR_PLL3RDY)) != 0U)
        return NX_ERROR_BUSY;
#endif
#endif
    const uint32_t hsi = RCC_CR_HSION | RCC_CR_HSIRDY;
    if ((RCC->CR & hsi) != hsi)
        return NX_ERROR_IO;
    if (!nx_stm32f1_write_masked(&RCC->CFGR, RCC_CFGR_SW, RCC_CFGR_SW_HSI))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CFGR, RCC_CFGR_SWS, RCC_CFGR_SWS_HSI))
        return NX_ERROR_TIMEOUT;
    nx_arch_isb();
    SystemCoreClock = 8000000U;

    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_CSSON | RCC_CR_PLLON, 0U))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_PLLRDY, 0U))
        return NX_ERROR_TIMEOUT;
#if defined(NX_STM32F1_CONNECTIVITY_PLL2)
    /* Disconnect the stopped main PLL from PLL2 before retiring PLL2.
     * HSI drives SYSCLK directly throughout, without starting the PLL on HSI/2.
     */
    if (!nx_stm32f1_write_masked(&RCC->CFGR, RCC_CFGR_PLLSRC, 0U) ||
        !nx_stm32f1_write_masked(&RCC->CR, RCC_CR_PLL2ON, 0U))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_PLL2RDY, 0U))
        return NX_ERROR_TIMEOUT;
    if (!nx_stm32f1_write_masked(&RCC->CFGR2, PLL2_FIELDS, 0U))
        return NX_ERROR_IO;
#endif
    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_HSEON, 0U))
        return NX_ERROR_IO;
    if (!clock_wait(&RCC->CR, RCC_CR_HSERDY, 0U))
        return NX_ERROR_TIMEOUT;
    if (!nx_stm32f1_write_masked(&RCC->CR, RCC_CR_HSEBYP, 0U) ||
        !nx_stm32f1_write_masked(&RCC->CFGR, PLL_FIELDS | BUS_FIELDS, 0U) ||
        !nx_stm32f1_write_masked(&FLASH->ACR, FLASH_ACR_LATENCY, 0U) ||
        !hsi8_ready() || !clock_idle())
        return NX_ERROR_IO;

    effects &= (uint8_t)~CLOCK_CONFIG;
    return NX_SUCCESS;
}
#endif

/** \brief Reject a retained timer configuration before generating any event. */
static bool timer_idle(void) {
    return TIM2->CR1 == 0U && TIM2->CR2 == 0U && TIM2->SMCR == 0U &&
           TIM2->DIER == 0U && TIM2->CCER == 0U && TIM2->CCMR1 == 0U &&
           TIM2->CCMR2 == 0U && TIM2->DCR == 0U && TIM2->SR == 0U &&
           TIM2->CNT == 0U && TIM2->PSC == 0U && TIM2->ARR == UINT16_MAX &&
           TIM2->CCR1 == 0U && TIM2->CCR2 == 0U && TIM2->CCR3 == 0U &&
           TIM2->CCR4 == 0U;
}

/** \brief Finish setup by loading the prescaler while the counter is stopped.
 */
static nx_result_t start_timer(void) {
    if (!nx_stm32f1_write_masked(&TIM2->PSC, UINT16_MAX, TIMER_PRESCALER) ||
        !nx_stm32f1_write_masked(&TIM2->CR2, TIM_CR2_MMS, TIM_CR2_MMS_0))
        return NX_ERROR_IO;

    /* MMS reset forwards UG as TRGO. Use the stopped CEN signal instead
     * while loading PSC, so this setup cannot release a borrowed trigger. */
    NX_STM32F1_WRITE(&TIM2->EGR, TIM_EGR_UG);
    nx_arch_dsb();
    unsigned spins = TIMER_SYNC_POLLS;
    while ((TIM2->SR & TIM_SR_UIF) == 0U) {
        if (--spins == 0U)
            return NX_ERROR_TIMEOUT;
    }
    NX_STM32F1_WRITE(&TIM2->SR, ~(uint32_t)TIM_SR_UIF);
    nx_arch_dsb();
    if ((TIM2->SR & TIM_SR_UIF) != 0U ||
        !nx_stm32f1_write_masked(&TIM2->CR2, TIM_CR2_MMS, 0U))
        return NX_ERROR_IO;

    /* Publish the epoch and activate its sources within the same mask. */
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    priority_before = (uint8_t)NVIC_GetPriority(TIM2_IRQn);
    effects |= TIMER_VECTOR;
    NVIC_SetPriority(TIM2_IRQn, 0U);
    NVIC_ClearPendingIRQ(TIM2_IRQn);
    NVIC_EnableIRQ(TIM2_IRQn);
    nx_arch_dsb();
    nx_arch_isb();
    active = NVIC_GetEnableIRQ(TIM2_IRQn) != 0U &&
             NVIC_GetPendingIRQ(TIM2_IRQn) == 0U &&
             NVIC_GetPriority(TIM2_IRQn) == 0U &&
             nx_stm32f1_write_masked(&TIM2->DIER, TIM_DIER_UIE, TIM_DIER_UIE) &&
             nx_stm32f1_write_masked(&TIM2->CR1, TIM_CR1_CEN, TIM_CR1_CEN);
    const nx_result_t result = active ? NX_SUCCESS : NX_ERROR_IO;
    nx_arch_irq_restore(saved);
    return result;
}

/** \brief Withdraw the hardware IRQ before returning its clock and registers.
 */
static nx_result_t withdraw_timer(void) {
    if (!nx_stm32f1_write_masked(&TIM2->DIER, TIM_DIER_UIE, 0U) ||
        !nx_stm32f1_write_masked(&TIM2->CR1, TIM_CR1_CEN, 0U))
        return NX_ERROR_IO;
    if ((effects & TIMER_VECTOR) != 0U) {
        NVIC_DisableIRQ(TIM2_IRQn);
        NVIC_ClearPendingIRQ(TIM2_IRQn);
        nx_arch_dsb();
        nx_arch_isb();
        if (NVIC_GetEnableIRQ(TIM2_IRQn) != 0U ||
            NVIC_GetPendingIRQ(TIM2_IRQn) != 0U ||
            NVIC_GetActive(TIM2_IRQn) != 0U)
            return NX_ERROR_IO;
        NVIC_SetPriority(TIM2_IRQn, priority_before);
        nx_arch_dsb();
        if (NVIC_GetPriority(TIM2_IRQn) != priority_before)
            return NX_ERROR_IO;
        effects &= (uint8_t)~TIMER_VECTOR;
    }
    /* A register lease is only admitted from reset state. Reset it before
     * release, so a subsequent acquisition can prove the same baseline. */
    const bool asserted = nx_stm32f1_write_masked(
        &RCC->APB1RSTR, RCC_APB1RSTR_TIM2RST, RCC_APB1RSTR_TIM2RST);
    if (!nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_TIM2RST, 0U) ||
        !asserted || !timer_idle())
        return NX_ERROR_IO;
    effects &= (uint8_t)~TIMER_REGISTERS;
    return NX_SUCCESS;
}

/** \brief Release the actual retained effects, including failed startup. */
static nx_result_t release_system(void) {
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    active = false;
    nx_arch_irq_restore(saved);
    if ((effects & TIMER_REGISTERS) != 0U) {
        nx_result_t result = withdraw_timer();
        if (result != NX_SUCCESS)
            return result;
    }
    if ((effects & TIMER_GATE) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM2EN, 0U))
            return NX_ERROR_IO;
        effects &= (uint8_t)~TIMER_GATE;
    }
#if defined(NX_STM32F1_PROFILE_CORE_HZ)
    if ((effects & CLOCK_CONFIG) != 0U)
        return clock_stop();
#endif
    return NX_SUCCESS;
}

nx_platform_start_result_t
nx_stm32f1_platform_system_start(const nx_stm32f1_platform_config_t* config) {
    nx_platform_start_result_t result = {NX_SUCCESS, NX_SUCCESS, effects};
    if (!nx_stm32f1_cold_context()) {
        result.primary = NX_ERROR_CONTEXT;
        return result;
    }
    if (config == NULL || config->flash_bytes == 0U) {
        result.primary = NX_ERROR_INVALID;
        return result;
    }
    if (effects != 0U) {
        result.primary = NX_ERROR_STATE;
        return result;
    }
#if defined(NX_STM32F1_STOP_OWNER)
    if (time_epoch == UINT64_MAX) {
        result.primary = NX_ERROR_EXHAUSTED;
        return result;
    }
#endif
    /* ES096 2.2.2 excludes ordinary DBGMCU reads. The size halfword is a
     * density check only. Physical part and cut belonging remain external. */
    if ((uint32_t)NX_STM32F1_FLASH_KIB() * 1024U != config->flash_bytes) {
        result.primary = NX_ERROR_IO;
        return result;
    }
    if (!hsi8_ready() || (RCC->APB1ENR & RCC_APB1ENR_TIM2EN) != 0U ||
        (RCC->APB1RSTR & RCC_APB1RSTR_TIM2RST) != 0U ||
        NVIC_GetEnableIRQ(TIM2_IRQn) != 0U ||
        NVIC_GetPendingIRQ(TIM2_IRQn) != 0U ||
        NVIC_GetActive(TIM2_IRQn) != 0U) {
        result.primary = NX_ERROR_BUSY;
        return result;
    }
    capture_reset_cause();
#if defined(NX_STM32F1_PROFILE_CORE_HZ)
    if (!clock_idle()) {
        result.primary = NX_ERROR_BUSY;
        return result;
    }
    result.primary = clock_start();
    if (result.primary != NX_SUCCESS) {
        result.cleanup = release_system();
        result.remaining_effects = effects;
        return result;
    }
    effects |= TIMER_GATE;
#else
    effects = TIMER_GATE;
#endif
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM2EN,
                                 RCC_APB1ENR_TIM2EN)) {
        result.primary = NX_ERROR_IO;
    } else if (!timer_idle()) {
        result.primary = NX_ERROR_BUSY;
    } else {
        effects |= TIMER_REGISTERS;
        elapsed_us = 0U;
        result.primary = start_timer();
#if defined(NX_STM32F1_STOP_OWNER)
        if (result.primary == NX_SUCCESS)
            ++time_epoch;
#endif
    }
    if (result.primary != NX_SUCCESS) {
        result.cleanup = release_system();
        result.remaining_effects = effects;
    }
    return result;
}

#if defined(NX_STM32F1_STOP_OWNER)
bool nx_stm32f1_stop_time_ready(void) {
    return active && time_epoch != 0U && time_epoch != UINT64_MAX &&
           effects == (TIMER_GATE | TIMER_REGISTERS | TIMER_VECTOR) &&
           hsi8_ready();
}

nx_result_t nx_stm32f1_stop_time_suspend(nx_stm32f1_stop_receipt_t* receipt) {
    if (!nx_stm32f1_write_masked(&TIM2->CR1, TIM_CR1_CEN, 0U))
        return NX_ERROR_IO;
    /* Freeze CNT first. A final UIF racing the mask is included before the
     * retired owner's pending vector is removed. */
    receipt->previous_epoch = time_epoch;
    receipt->before_us = nx_time_now_us();
    return release_system();
}

nx_result_t nx_stm32f1_stop_time_restore(nx_stm32f1_stop_receipt_t* receipt) {
    if (effects != 0U || !hsi8_ready() ||
        (RCC->APB1ENR & RCC_APB1ENR_TIM2EN) != 0U ||
        (RCC->APB1RSTR & RCC_APB1RSTR_TIM2RST) != 0U ||
        NVIC_GetEnableIRQ(TIM2_IRQn) != 0U ||
        NVIC_GetPendingIRQ(TIM2_IRQn) != 0U || NVIC_GetActive(TIM2_IRQn) != 0U)
        return NX_ERROR_IO;
    effects = TIMER_GATE;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_TIM2EN,
                                 RCC_APB1ENR_TIM2EN))
        return NX_ERROR_IO;
    if (!timer_idle())
        return NX_ERROR_IO;
    effects |= TIMER_REGISTERS;
    elapsed_us = 0U;
    const nx_result_t result = start_timer();
    if (result == NX_SUCCESS) {
        receipt->current_epoch = ++time_epoch;
        receipt->after_us = nx_time_now_us();
    }
    return result;
}
#endif

nx_result_t
nx_stm32f1_platform_no_resources(const nx_stm32f1_platform_config_t* config) {
    return config != NULL ? NX_SUCCESS : NX_ERROR_INVALID;
}

/** \brief Recheck the selected run profile without modifying retained clocks.
 */
static bool run_clock_ready(void) {
#if defined(NX_STM32F1_PROFILE_CORE_HZ)
    const uint32_t sources = RCC_CR_HSION | RCC_CR_HSIRDY | RCC_CR_HSEON |
                             RCC_CR_HSERDY | RCC_CR_CSSON | RCC_CR_PLLON |
                             RCC_CR_PLLRDY;
    const uint32_t bypass = NEXUS_CLOCK_HSE_BYPASS ? RCC_CR_HSEBYP : 0U;
    const uint32_t fields =
        PLL_FIELDS | BUS_FIELDS | RCC_CFGR_SW | RCC_CFGR_SWS;
    const uint32_t settings =
        RUN_CLOCK_SETTINGS | RCC_CFGR_SW_PLL | RCC_CFGR_SWS_PLL;
#if defined(NX_STM32F1_CONNECTIVITY_PLL2)
    const uint32_t pll2 = RCC_CR_PLL2ON | RCC_CR_PLL2RDY;
    if ((RCC->CR & pll2) != pll2 || (RCC->CFGR2 & PLL2_FIELDS) != PLL2_SETTINGS)
        return false;
#endif
#if defined(NX_STM32F1_RMII_MCO)
    const uint32_t pll3 = RCC_CR_PLL3ON | RCC_CR_PLL3RDY;
    if ((RCC->CR & pll3) != pll3 ||
        (RCC->CFGR2 & RCC_CFGR2_PLL3MUL) != RCC_CFGR2_PLL3MUL10 ||
        (RCC->CFGR & RCC_CFGR_MCO) != RCC_CFGR_MCO_PLL3CLK)
        return false;
#endif
    return SystemCoreClock == NX_STM32F1_PROFILE_CORE_HZ &&
           (RCC->CR & (sources | RCC_CR_HSEBYP)) == (sources | bypass) &&
           (RCC->CFGR & fields) == settings &&
           (FLASH->ACR & (FLASH_ACR_LATENCY | FLASH_ACR_HLFCYA)) ==
               FLASH_LATENCY &&
           (FLASH->SR & FLASH_SR_BSY) == 0U;
#else
    return SystemCoreClock == 8000000U && hsi8_ready();
#endif
}

nx_result_t nx_stm32f1_platform_resources_resume(
    const nx_stm32f1_platform_config_t* config) {
    if (config == NULL)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
#if defined(NX_STM32F1_TIMEBASE_LOWPOWER)
    if (nx_stm32f1_lowpower_busy())
        return NX_ERROR_BUSY;
#endif
    if (!nx_stm32f1_system_live() || !run_clock_ready() ||
        (RCC->APB1ENR & RCC_APB1ENR_TIM2EN) == 0U ||
        (RCC->APB1RSTR & RCC_APB1RSTR_TIM2RST) != 0U ||
        TIM2->CR1 != TIM_CR1_CEN || TIM2->SMCR != 0U ||
        TIM2->PSC != TIMER_PRESCALER || TIM2->ARR != UINT16_MAX ||
        TIM2->DIER != TIM_DIER_UIE || NVIC_GetEnableIRQ(TIM2_IRQn) == 0U ||
        NVIC_GetPriority(TIM2_IRQn) != 0U)
        return NX_ERROR_STATE;
    return NX_SUCCESS;
}

nx_result_t
nx_stm32f1_platform_system_release(const nx_stm32f1_platform_config_t* config,
                                   bool started) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (config == NULL)
        return NX_ERROR_INVALID;
#if defined(NX_STM32F1_TIMEBASE_LOWPOWER)
    if (nx_stm32f1_lowpower_busy())
        return NX_ERROR_BUSY;
#endif
    return !started && effects != 0U ? NX_ERROR_STATE : release_system();
}

bool nx_stm32f1_system_live(void) {
    if (!nx_arch_is_privileged())
        return false;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    const bool live = active;
    nx_arch_irq_restore(saved);
    return live;
}

nx_time_us_t nx_time_now_us(void) {
    if (!nx_arch_is_privileged())
        return 0U;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_time_us_t now = 0U;
    if (active) {
        now = elapsed_us + (TIM2->CNT & UINT16_MAX);
        /* Counter-before-flag ordering permits a wrap between reads. Observe
         * CNT a second time with the pending wrap folded into the epoch. */
        if ((TIM2->SR & TIM_SR_UIF) != 0U) {
            now = elapsed_us + TIMER_PERIOD_US + (TIM2->CNT & UINT16_MAX);
        }
    }
    nx_arch_irq_restore(saved);
    return now;
}

void TIM2_IRQHandler(void) {
    if ((effects & TIMER_VECTOR) == 0U)
        return;
    if ((TIM2->SR & TIM_SR_UIF) == 0U) {
#if defined(NX_STM32F1_TIMEBASE_LOWPOWER)
        nx_stm32f1_lowpower_alarm_irq();
#endif
        return;
    }
    NX_STM32F1_WRITE(&TIM2->SR, ~(uint32_t)TIM_SR_UIF);
    nx_arch_dsb();
    if ((TIM2->SR & TIM_SR_UIF) != 0U ||
        (active && elapsed_us > UINT64_MAX - 3U * TIMER_PERIOD_US)) {
        /* A lost epoch cannot satisfy already accepted finite deadlines. */
        (void)nx_arch_irq_save();
        active = false;
        NVIC_DisableIRQ(TIM2_IRQn);
        nx_arch_dsb();
        nx_fault_observe(NX_FAULT_PLATFORM, NX_ERROR_IO, __FILE__, __LINE__);
        for (;;) {
        }
    }
    if (active)
        elapsed_us += TIMER_PERIOD_US;
    nx_arch_dsb();
#if defined(NX_STM32F1_TIMEBASE_LOWPOWER)
    nx_stm32f1_lowpower_alarm_irq();
#endif
}

#if defined(NX_STM32F1_PROFILE_CORE_HZ)
void NMI_Handler(void);

/** \brief CSS may switch to HSI in hardware; the old epoch cannot resume. */
void NMI_Handler(void) {
    (void)nx_arch_irq_save();
    active = false;
    NX_STM32F1_WRITE(&RCC->CIR, RCC_CIR_CSSC);
    nx_arch_dsb();
    nx_fault_observe(NX_FAULT_PLATFORM, NX_ERROR_IO, __FILE__, __LINE__);
    for (;;) {
    }
}
#endif
