/**
 * \file            uart_route.c
 * \brief           GD32F403 USART0 clock and default AFIO route ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gd32f403_usart.h"
#include "nexus/arch/arch.h"
#include "system.h"
#ifdef NX_GD403_GPIO_PORT_MASK
#include "gpio.h"
#endif

#define ROUTE_PINS (GPIO_PIN_9 | GPIO_PIN_10)
#define ROUTE_FIELDS                                                           \
    (GPIO_CTL1_MD9 | GPIO_CTL1_CTL9 | GPIO_CTL1_MD10 | GPIO_CTL1_CTL10)
#define ROUTE_GATES (RCU_APB2EN_AFEN | RCU_APB2EN_PAEN | RCU_APB2EN_USART0EN)
#define ROUTE_RESETS                                                           \
    (RCU_APB2RST_AFRST | RCU_APB2RST_PARST | RCU_APB2RST_USART0RST)
/* CTL1 bits 7:4 select PA9 alternate-function push-pull at 2 MHz.
 * Bits 11:8 select floating input on PA10 (User Manual 8.5.2). */
#define ROUTE_MODE UINT32_C(0x04a0)

static uint32_t s_owned_gates;
static uint32_t s_saved_fields;
static bool s_pins_owned;

bool nx_gd403_uart_resources_held(void) {
    return s_owned_gates != 0U;
}

static bool pins_locked(void) {
    const uint32_t lock = GPIO_LOCK(GPIOA);
    return (lock & GPIO_LOCK_LKK) != 0U && (lock & ROUTE_PINS) != 0U;
}

static bool irq_live(void) {
    return NVIC_GetEnableIRQ(USART0_IRQn) != 0U ||
           NVIC_GetPendingIRQ(USART0_IRQn) != 0U ||
           NVIC_GetActive(USART0_IRQn) != 0U;
}

static bool task_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief Preserve clocks already held by another APB2 user. */
static nx_result_t release_gates(void) {
    if ((s_owned_gates & RCU_APB2EN_USART0EN) != 0U)
        rcu_periph_clock_disable(RCU_USART0);
    if ((s_owned_gates & RCU_APB2EN_PAEN) != 0U)
        rcu_periph_clock_disable(RCU_GPIOA);
    if ((s_owned_gates & RCU_APB2EN_AFEN) != 0U)
        rcu_periph_clock_disable(RCU_AF);
    nx_arch_dsb();
    if ((RCU_APB2EN & s_owned_gates) != 0U)
        return NX_ERROR_IO;
    s_owned_gates = 0U;
    return NX_SUCCESS;
}

static nx_result_t acquire_route(void) {
    if (s_owned_gates != 0U || (RCU_APB2EN & RCU_APB2EN_USART0EN) != 0U ||
        (RCU_APB2RST & ROUTE_RESETS) != 0U || irq_live())
        return NX_ERROR_BUSY;
    s_owned_gates = (uint32_t)ROUTE_GATES & ~RCU_APB2EN;
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(RCU_GPIOA);
    rcu_periph_clock_enable(RCU_USART0);
    nx_arch_dsb();
    if ((RCU_APB2EN & ROUTE_GATES) != ROUTE_GATES)
        return NX_ERROR_IO;
    if (pins_locked() || (AFIO_PCF0 & AFIO_PCF0_USART0_REMAP) != 0U ||
        USART_CTL0(USART0) != 0U) {
        nx_result_t cleanup = release_gates();
        return cleanup == NX_SUCCESS ? NX_ERROR_BUSY : cleanup;
    }
    s_saved_fields = GPIO_CTL1(GPIOA) & ROUTE_FIELDS;
    s_pins_owned = true;
    gpio_init(GPIOA, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, GPIO_PIN_10);
    gpio_init(GPIOA, GPIO_MODE_AF_PP, GPIO_OSPEED_2MHZ, GPIO_PIN_9);
    nx_arch_dsb();
    return (GPIO_CTL1(GPIOA) & ROUTE_FIELDS) == ROUTE_MODE ? NX_SUCCESS
                                                           : NX_ERROR_IO;
}

nx_result_t nx_gd403_resources_acquire(void) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (!nx_gd403_system_ready())
        return NX_ERROR_STATE;
#ifdef NX_GD403_GPIO_PORT_MASK
    nx_result_t banks = nx_gd403_gpio_banks_acquire();
    if (banks != NX_SUCCESS)
        return banks;
#endif
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t result = acquire_route();
    nx_arch_irq_restore(mask);
    return result;
}

static nx_result_t release_route(void) {
    if (s_pins_owned) {
        if ((RCU_APB2EN & ROUTE_GATES) != ROUTE_GATES)
            return NX_ERROR_IO;
        if (irq_live() || (USART_CTL0(USART0) & USART_CTL0_UEN) != 0U ||
            pins_locked())
            return NX_ERROR_BUSY;
        /* Preserve all other fields, the separate speed register, and latch. */
        GPIO_CTL1(GPIOA) =
            (GPIO_CTL1(GPIOA) & ~(uint32_t)ROUTE_FIELDS) | s_saved_fields;
        nx_arch_dsb();
        if ((GPIO_CTL1(GPIOA) & ROUTE_FIELDS) != s_saved_fields)
            return NX_ERROR_IO;
        s_pins_owned = false;
    }
    return release_gates();
}

nx_result_t nx_gd403_resources_release(void) {
    if (!task_context())
        return NX_ERROR_CONTEXT;
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    const nx_result_t released = release_route();
    nx_arch_irq_restore(mask);
#ifdef NX_GD403_GPIO_PORT_MASK
    if (released == NX_SUCCESS)
        return nx_gd403_gpio_banks_release();
#endif
    return released;
}
