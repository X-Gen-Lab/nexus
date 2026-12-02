/**
 * \file            system.c
 * \brief           GD32 run clock and owned microsecond timebase
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#include "nexus/core/fault.h"
#include "nexus/io/watchdog.h"

#if !defined(NX_GD32_GPIO_GATES) || !defined(NX_GD32_UART_SELECTED)
#error "The selected assembly must declare its GPIO gates and UART users"
#endif

static uint32_t s_boot_reset_flags;

#ifndef NX_GD32_DMA1_SELECTED
#define NX_GD32_DMA1_SELECTED 0
#endif
#ifndef NX_GD32_SHARED_SYSCFG
#define NX_GD32_SHARED_SYSCFG 0
#endif
_Static_assert((NX_GD32_GPIO_GATES & ~UINT32_C(0x1ff)) == 0U,
               "Only the nine AHB1 GPIO bank gates may be selected");

static volatile uint64_t s_overflow_us;
static volatile bool s_clock_live;
/* Keep the last acknowledged state so failed withdrawal can be retried. */
static enum { TIMER_FREE, TIMER_GATE, TIMER_RUNNING, TIMER_IN_RESET } s_timer;
static uint32_t s_irq_priority;
static bool s_resources;
static uint32_t s_owned_ahb_gates;
#if NX_GD32_SHARED_SYSCFG
static uint32_t s_owned_apb2_gates;
#endif
static bool s_uart_route;
static uint32_t s_gpio_mode;
static uint32_t s_gpio_type;
static uint32_t s_gpio_speed;
static uint32_t s_gpio_pull;
static uint32_t s_gpio_af;

#if defined(NX_GD32_PLL240) || defined(NX_GD32_PLL168)
#include "pll_run.h"
#define TIMER1_PRESCALER   ((NX_GD32_PLL_RUN_TIMER_HZ / 1000000U) - 1U)
#define system_clock_ready nx_gd32_pll_run_ready
#else
#define TIMER1_PRESCALER   15U
#define system_clock_ready reset_clock
#endif

uint32_t SystemCoreClock = IRC16M_VALUE;

void _init(void);
void _fini(void);
/** \brief Newlib startup has no platform-owned pre-constructor operation. */
__attribute__((weak)) void _init(void) {
}
/** \brief Newlib shutdown has no implicit hardware lifecycle operation. */
__attribute__((weak)) void _fini(void) {
}

extern const uint32_t __gVectors[];

#if defined(NX_GD32_UART_RX_ONLY)
#define NX_UART_PADS      GPIO_PIN_10
#define NX_UART_FIELDS    (UINT32_C(3) << 20U)
#define NX_UART_AF_FIELDS UINT32_C(0x00000f00)
#else
#define NX_UART_PADS      (GPIO_PIN_9 | GPIO_PIN_10)
#define NX_UART_FIELDS    ((UINT32_C(3) << 18U) | (UINT32_C(3) << 20U))
#define NX_UART_AF_FIELDS UINT32_C(0x00000ff0)
#endif

/** \brief The reference never changes a foreign oscillator or divider. */
static bool reset_clock(void) {
    return (RCU_CTL & (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB)) ==
               (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB) &&
           (RCU_CTL & (RCU_CTL_PLLEN | RCU_CTL_HXTALEN)) == 0U &&
           (RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC |
                        RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC)) == 0U;
}

#if defined(NX_GD32_OPTIONAL_RAM)
#include "nexus_config.h"

/* The linker emits word-aligned DATA and BSS ranges for each selected bank.
 * NOINIT has a separate range. Volatile accesses keep reset independent of
 * libc. */
static void initialize_ram(uintptr_t data, uintptr_t data_end,
                           const uint32_t* load, uintptr_t bss,
                           uintptr_t bss_end) {
    for (; data < data_end; data += sizeof(uint32_t))
        *(volatile uint32_t*)data = *load++;
    for (; bss < bss_end; bss += sizeof(uint32_t))
        *(volatile uint32_t*)bss = 0U;
}

static void initialize_optional_ram(void) {
#if NEXUS_MEMORY_TCM
    extern uint32_t __nx_tcm_data_start[], __nx_tcm_data_end[],
        __nx_tcm_data_load[], __nx_tcm_bss_start[], __nx_tcm_bss_end[];
    RCU_AHB1EN |= RCU_AHB1EN_TCMSRAMEN;
    nx_arch_dsb();
    if (!(RCU_AHB1EN & RCU_AHB1EN_TCMSRAMEN)) {
        /* A retained clock state may differ from the reset default. Never
         * enter constructors with unreachable or uninitialized objects. */
        __disable_irq();
        for (;;)
            __WFI();
    }
    initialize_ram((uintptr_t)__nx_tcm_data_start, (uintptr_t)__nx_tcm_data_end,
                   __nx_tcm_data_load, (uintptr_t)__nx_tcm_bss_start,
                   (uintptr_t)__nx_tcm_bss_end);
#endif
#if NEXUS_MEMORY_ADDSRAM
    extern uint32_t __nx_addsram_data_start[], __nx_addsram_data_end[],
        __nx_addsram_data_load[], __nx_addsram_bss_start[],
        __nx_addsram_bss_end[];
    initialize_ram((uintptr_t)__nx_addsram_data_start,
                   (uintptr_t)__nx_addsram_data_end, __nx_addsram_data_load,
                   (uintptr_t)__nx_addsram_bss_start,
                   (uintptr_t)__nx_addsram_bss_end);
#endif
    nx_arch_dsb();
}
#endif

/** \brief Sample reset evidence before constructors or application code. */
void SystemInit(void) {
    s_boot_reset_flags = RCU_RSTSCK;
    SCB->CPACR |= UINT32_C(0x00f00000);
    SCB->VTOR = (uint32_t)(uintptr_t)__gVectors;
    nx_arch_dsb();
    nx_arch_isb();
#if defined(NX_GD32_OPTIONAL_RAM)
    initialize_optional_ram();
#endif
}

/** \brief Report each captured reset flag without clearing shared RCU state. */
uint32_t nx_reset_cause(void) {
    const uint32_t raw = s_boot_reset_flags;
    return ((raw & RCU_RSTSCK_PORRSTF) ? NX_RESET_POWER_ON : 0U) |
           ((raw & RCU_RSTSCK_EPRSTF) ? NX_RESET_PIN : 0U) |
           ((raw & RCU_RSTSCK_SWRSTF) ? NX_RESET_SOFTWARE : 0U) |
           ((raw & RCU_RSTSCK_FWDGTRSTF) ? NX_RESET_IWDG : 0U) |
           ((raw & RCU_RSTSCK_WWDGTRSTF) ? NX_RESET_WWDG : 0U) |
           ((raw & RCU_RSTSCK_LPRSTF) ? NX_RESET_LOW_POWER : 0U) |
           ((raw & RCU_RSTSCK_BORRSTF) ? NX_RESET_BROWNOUT : 0U);
}

/** \brief Query readiness without treating numeric zero as a clock proof. */
bool nx_gd32_system_ready(void) {
    return s_clock_live && system_clock_ready() &&
           (RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U &&
           (TIMER_CTL0(TIMER1) & TIMER_CTL0_CEN) != 0U &&
           (TIMER_DMAINTEN(TIMER1) & TIMER_DMAINTEN_UPIE) != 0U &&
           TIMER_PSC(TIMER1) == TIMER1_PRESCALER &&
           TIMER_CAR(TIMER1) == UINT32_MAX &&
           NVIC_GetEnableIRQ(TIMER1_IRQn) != 0U;
}

/** \brief Enter the selected clock and start its private microsecond timer.
 */
nx_platform_start_result_t nx_gd32_system_start(void) {
    nx_platform_start_result_t result = {NX_SUCCESS, NX_SUCCESS, 0U};
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        result.primary = NX_ERROR_CONTEXT;
        return result;
    }
    if (s_timer != TIMER_FREE
#if defined(NX_GD32_PLL240) || defined(NX_GD32_PLL168)
        || nx_gd32_pll_run_claimed()
#endif
    ) {
        result.primary = NX_ERROR_BUSY;
        result.remaining_effects = 1U;
        return result;
    }
    if (!reset_clock() || (RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U ||
        (RCU_APB1RST & RCU_APB1RST_TIMER1RST) != 0U ||
        NVIC_GetEnableIRQ(TIMER1_IRQn) != 0U ||
        NVIC_GetPendingIRQ(TIMER1_IRQn) != 0U ||
        NVIC_GetActive(TIMER1_IRQn) != 0U) {
        result.primary = NX_ERROR_BUSY;
        return result;
    }
#if defined(NX_GD32_PLL240) || defined(NX_GD32_PLL168)
    result = nx_gd32_pll_run_start();
    if (result.primary != NX_SUCCESS)
        return result;
#endif
    rcu_periph_clock_enable(RCU_TIMER1);
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_TIMER1EN) == 0U) {
        result.primary = NX_ERROR_IO;
        result.cleanup = nx_gd32_system_release(true);
        result.remaining_effects = result.cleanup == NX_SUCCESS ? 0U : 1U;
        return result;
    }
    s_timer = TIMER_GATE;
    /* A gated register block could have hidden a foreign configuration. The
     * gate receipt never grants permission to reset that foreign controller. */
    if (TIMER_CTL0(TIMER1) != 0U || TIMER_CTL1(TIMER1) != 0U ||
        TIMER_SMCFG(TIMER1) != 0U || TIMER_DMAINTEN(TIMER1) != 0U ||
        TIMER_CHCTL0(TIMER1) != 0U || TIMER_CHCTL1(TIMER1) != 0U ||
        TIMER_CHCTL2(TIMER1) != 0U || TIMER_PSC(TIMER1) != 0U) {
        result.primary = NX_ERROR_BUSY;
        result.cleanup = nx_gd32_system_release(true);
        result.remaining_effects = result.cleanup == NX_SUCCESS ? 0U : 1U;
        return result;
    }
    s_irq_priority = NVIC_GetPriority(TIMER1_IRQn);
    s_timer = TIMER_RUNNING;
    timer_parameter_struct timer;
    timer_struct_para_init(&timer);
    timer.prescaler = TIMER1_PRESCALER;
    timer.period = UINT32_MAX;
    timer_init(TIMER1, &timer);
    timer_counter_value_config(TIMER1, 0U);
    timer_interrupt_flag_clear(TIMER1, TIMER_INT_UP);
    timer_interrupt_enable(TIMER1, TIMER_INT_UP);
    s_overflow_us = 0U;
    NVIC_SetPriority(TIMER1_IRQn, 0U);
    NVIC_ClearPendingIRQ(TIMER1_IRQn);
    NVIC_EnableIRQ(TIMER1_IRQn);
    timer_enable(TIMER1);
    nx_arch_dsb();
    nx_arch_isb();
    s_clock_live = true;
    if (!nx_gd32_system_ready() || NVIC_GetPriority(TIMER1_IRQn) != 0U) {
        s_clock_live = false;
        result.primary = NX_ERROR_IO;
        result.cleanup = nx_gd32_system_release(true);
        result.remaining_effects = result.cleanup == NX_SUCCESS ? 0U : 1U;
    }
    return result;
}

/** \brief Account one observed wrap; service must precede the next full wrap.
 */
void TIMER1_IRQHandler(void) {
    if (s_clock_live &&
        timer_interrupt_flag_get(TIMER1, TIMER_INT_UP) != RESET) {
        timer_interrupt_flag_clear(TIMER1, TIMER_INT_UP);
        if (timer_interrupt_flag_get(TIMER1, TIMER_INT_UP) != RESET ||
            s_overflow_us > UINT64_MAX - (UINT64_C(1) << 32U)) {
            s_clock_live = false;
            timer_interrupt_disable(TIMER1, TIMER_INT_UP);
            NVIC_DisableIRQ(TIMER1_IRQn);
            (void)nx_arch_irq_save();
            nx_fault_observe(NX_FAULT_PLATFORM, NX_ERROR_IO,
                             "gd32 reference timer", 0U);
            for (;;) {
                nx_arch_dsb();
            }
        } else {
            s_overflow_us += UINT64_C(1) << 32U;
        }
    }
    nx_arch_dsb();
}

/** \brief Snapshot one live domain without clearing its owned overflow fact. */
nx_time_us_t nx_time_now_us(void) {
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    uint64_t result = UINT64_MAX;
    if (nx_gd32_system_ready()) {
        uint64_t base = s_overflow_us;
        uint32_t count = timer_counter_read(TIMER1);
        if (timer_interrupt_flag_get(TIMER1, TIMER_INT_UP) != RESET) {
            base += UINT64_C(1) << 32U;
            count = timer_counter_read(TIMER1);
        }
        result = base + count;
    }
    nx_arch_irq_restore(saved);
    return result;
}

/** \brief Restore only gates acquired by this cold transaction. */
static bool release_shared_gates(void) {
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    RCU_AHB1EN &= ~s_owned_ahb_gates;
#if NX_GD32_SHARED_SYSCFG
    if (s_owned_apb2_gates != 0U)
        RCU_APB2EN &= ~s_owned_apb2_gates;
#endif
    nx_arch_dsb();
    /* Drop each acknowledged bit before another owner can reacquire its gate.
     */
    s_owned_ahb_gates &= RCU_AHB1EN;
    bool released = s_owned_ahb_gates == 0U;
#if NX_GD32_SHARED_SYSCFG
    s_owned_apb2_gates &= RCU_APB2EN;
    released = released && s_owned_apb2_gates == 0U;
#endif
    nx_arch_irq_restore(mask);
    return released;
}

/** \brief Acquire shared clocks and the reviewed UART route. */
nx_result_t nx_gd32_resources_acquire(void) {
    if (s_resources)
        return NX_ERROR_BUSY;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    const uint32_t gates =
        (uint32_t)NX_GD32_GPIO_GATES |
        (NX_GD32_DMA1_SELECTED ? (uint32_t)RCU_AHB1EN_DMA1EN : 0U);
    if (gates == 0U && !NX_GD32_SHARED_SYSCFG)
        return NX_SUCCESS;
    if ((RCU_AHB1RST & gates) != 0U ||
        (NX_GD32_SHARED_SYSCFG && (RCU_APB2RST & RCU_APB2RST_SYSCFGRST) != 0U))
        return NX_ERROR_BUSY;
    if (NX_GD32_UART_SELECTED && ((RCU_APB2EN & RCU_APB2EN_USART0EN) != 0U ||
                                  NVIC_GetEnableIRQ(USART0_IRQn) != 0U ||
                                  NVIC_GetPendingIRQ(USART0_IRQn) != 0U ||
                                  NVIC_GetActive(USART0_IRQn) != 0U))
        return NX_ERROR_BUSY;
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    s_owned_ahb_gates = gates & ~RCU_AHB1EN;
    s_resources = true;
    s_uart_route = false;
    RCU_AHB1EN |= s_owned_ahb_gates;
#if NX_GD32_SHARED_SYSCFG
    /* Controllers borrow this gate until their independent stop has settled. */
    s_owned_apb2_gates = RCU_APB2EN_SYSCFGEN & ~RCU_APB2EN;
    if (s_owned_apb2_gates != 0U)
        RCU_APB2EN |= s_owned_apb2_gates;
#endif
    nx_arch_dsb();
    const bool powered = (RCU_AHB1EN & gates) == gates &&
                         (RCU_AHB1RST & gates) == 0U &&
                         (!NX_GD32_SHARED_SYSCFG ||
                          ((RCU_APB2EN & RCU_APB2EN_SYSCFGEN) != 0U &&
                           (RCU_APB2RST & RCU_APB2RST_SYSCFGRST) == 0U));
    nx_arch_irq_restore(mask);
    if (!powered)
        return NX_ERROR_IO;
    /* The gate can hide a previously locked pad. Do not touch AF or output
     * fields until the selected route has passed this live-bank check. */
    if (NX_GD32_UART_SELECTED && (GPIO_LOCK(GPIOA) & GPIO_LOCK_LKK) != 0U &&
        (GPIO_LOCK(GPIOA) & NX_UART_PADS) != 0U) {
        if (!release_shared_gates())
            return NX_ERROR_IO;
        s_resources = false;
        return NX_ERROR_BUSY;
    }
    if (NX_GD32_UART_SELECTED) {
        s_gpio_mode = GPIO_CTL(GPIOA) & NX_UART_FIELDS;
        s_gpio_type = GPIO_OMODE(GPIOA) & NX_UART_PADS;
        s_gpio_speed = GPIO_OSPD(GPIOA) & NX_UART_FIELDS;
        s_gpio_pull = GPIO_PUD(GPIOA) & NX_UART_FIELDS;
        s_gpio_af = GPIO_AFSEL1(GPIOA) & NX_UART_AF_FIELDS;
        s_uart_route = true;
    }
    if (NX_GD32_UART_SELECTED) {
        gpio_af_set(GPIOA, GPIO_AF_7, NX_UART_PADS);
        gpio_output_options_set(GPIOA, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ,
                                NX_UART_PADS);
        gpio_mode_set(GPIOA, GPIO_MODE_AF, GPIO_PUPD_NONE, NX_UART_PADS);
        rcu_periph_clock_enable(RCU_USART0);
    }
    nx_arch_dsb();
    if (NX_GD32_UART_SELECTED && ((GPIO_CTL(GPIOA) & NX_UART_FIELDS) !=
                                      (NX_UART_FIELDS & UINT32_C(0xaaaaaaaa)) ||
                                  (GPIO_OMODE(GPIOA) & NX_UART_PADS) != 0U ||
                                  (GPIO_OSPD(GPIOA) & NX_UART_FIELDS) !=
                                      (NX_UART_FIELDS & UINT32_C(0xaaaaaaaa)) ||
                                  (GPIO_PUD(GPIOA) & NX_UART_FIELDS) != 0U ||
                                  (GPIO_AFSEL1(GPIOA) & NX_UART_AF_FIELDS) !=
                                      (NX_UART_AF_FIELDS & UINT32_C(0x770)) ||
                                  (RCU_APB2EN & RCU_APB2EN_USART0EN) == 0U))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}

/** \brief Release after all controllers have joined. */
nx_result_t nx_gd32_resources_release(void) {
    if (!s_resources)
        return NX_SUCCESS;
    if (s_uart_route) {
        if ((USART_CTL0(USART0) & USART_CTL0_UEN) != 0U ||
            NVIC_GetEnableIRQ(USART0_IRQn) != 0U ||
            NVIC_GetActive(USART0_IRQn) != 0U)
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_USART0);
        nx_arch_dsb();
        if ((RCU_APB2EN & RCU_APB2EN_USART0EN) != 0U)
            return NX_ERROR_IO;
        GPIO_AFSEL1(GPIOA) =
            (GPIO_AFSEL1(GPIOA) & ~NX_UART_AF_FIELDS) | s_gpio_af;
        GPIO_OMODE(GPIOA) = (GPIO_OMODE(GPIOA) & ~NX_UART_PADS) | s_gpio_type;
        GPIO_OSPD(GPIOA) = (GPIO_OSPD(GPIOA) & ~NX_UART_FIELDS) | s_gpio_speed;
        GPIO_PUD(GPIOA) = (GPIO_PUD(GPIOA) & ~NX_UART_FIELDS) | s_gpio_pull;
        GPIO_CTL(GPIOA) = (GPIO_CTL(GPIOA) & ~NX_UART_FIELDS) | s_gpio_mode;
    }
    nx_arch_dsb();
    if (s_uart_route &&
        ((GPIO_AFSEL1(GPIOA) & NX_UART_AF_FIELDS) != s_gpio_af ||
         (GPIO_OMODE(GPIOA) & NX_UART_PADS) != s_gpio_type ||
         (GPIO_OSPD(GPIOA) & NX_UART_FIELDS) != s_gpio_speed ||
         (GPIO_PUD(GPIOA) & NX_UART_FIELDS) != s_gpio_pull ||
         (GPIO_CTL(GPIOA) & NX_UART_FIELDS) != s_gpio_mode))
        return NX_ERROR_IO;
    s_uart_route = false;
    if (!release_shared_gates())
        return NX_ERROR_IO;
    s_resources = false;
    return NX_SUCCESS;
}

/** \brief End this clock domain only after every consumer has quiesced. */
nx_result_t nx_gd32_system_release(bool started) {
    (void)started;
#if defined(NX_GD32_CTC_SELECTED)
    if ((RCU_ADDAPB1EN & RCU_ADDAPB1EN_CTCEN) ||
        (RCU_ADDCTL & RCU_ADDCTL_IRC48MEN))
        return NX_ERROR_BUSY;
#endif
    if (s_resources)
        return NX_ERROR_BUSY;
    if (s_timer == TIMER_FREE)
#if defined(NX_GD32_PLL240) || defined(NX_GD32_PLL168)
        return nx_gd32_pll_run_release();
#else
        return NX_SUCCESS;
#endif
    s_clock_live = false;
    if (s_timer == TIMER_RUNNING) {
        if ((RCU_APB1EN & RCU_APB1EN_TIMER1EN) == 0U)
            return NX_ERROR_IO;
        timer_interrupt_disable(TIMER1, TIMER_INT_UP);
        timer_disable(TIMER1);
        timer_interrupt_flag_clear(TIMER1, TIMER_INT_UP);
        NVIC_DisableIRQ(TIMER1_IRQn);
        NVIC_ClearPendingIRQ(TIMER1_IRQn);
        nx_arch_dsb();
        nx_arch_isb();
        if ((TIMER_CTL0(TIMER1) & TIMER_CTL0_CEN) != 0U ||
            (TIMER_DMAINTEN(TIMER1) & TIMER_DMAINTEN_UPIE) != 0U ||
            (TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U ||
            NVIC_GetEnableIRQ(TIMER1_IRQn) != 0U ||
            NVIC_GetPendingIRQ(TIMER1_IRQn) != 0U ||
            NVIC_GetActive(TIMER1_IRQn) != 0U)
            return NX_ERROR_IO;
        NVIC_SetPriority(TIMER1_IRQn, s_irq_priority);
        if (NVIC_GetPriority(TIMER1_IRQn) != s_irq_priority)
            return NX_ERROR_IO;
        rcu_periph_reset_enable(RCU_TIMER1RST);
        nx_arch_dsb();
        if ((RCU_APB1RST & RCU_APB1RST_TIMER1RST) == 0U)
            return NX_ERROR_IO;
        s_timer = TIMER_IN_RESET;
    }
    if (s_timer == TIMER_IN_RESET) {
        rcu_periph_reset_disable(RCU_TIMER1RST);
        nx_arch_dsb();
        if ((RCU_APB1RST & RCU_APB1RST_TIMER1RST) != 0U)
            return NX_ERROR_IO;
        s_timer = TIMER_GATE;
    }
    rcu_periph_clock_disable(RCU_TIMER1);
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_TIMER1EN) != 0U)
        return NX_ERROR_IO;
    s_timer = TIMER_FREE;
#if defined(NX_GD32_PLL240) || defined(NX_GD32_PLL168)
    return nx_gd32_pll_run_release();
#else
    return NX_SUCCESS;
#endif
}
