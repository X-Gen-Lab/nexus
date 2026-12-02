/**
 * \file            pins.c
 * \brief           GD32F470 open-drain I2C0 pad acquisition
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "drivers/i2c/instance.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"
#define BUS_LINES (GPIO_PIN_6 | GPIO_PIN_7)
#if defined(NX_GD32_SMBUS_HOST)
#define PADS          (BUS_LINES | GPIO_PIN_5)
#define FIELDS        UINT32_C(0xfc00)
#define AF_FIELDS     UINT32_C(0xfff00000)
#define SELECTED_MODE UINT32_C(0xa800)
#define AF4_PADS      UINT32_C(0x44400000)
#else
#define PADS          BUS_LINES
#define FIELDS        UINT32_C(0xf000)
#define AF_FIELDS     UINT32_C(0xff000000)
#define SELECTED_MODE UINT32_C(0xa000)
#define AF4_PADS      UINT32_C(0x44000000)
#endif
/** \brief Lifecycle and blocking traffic require the one unmasked task
 * executor. */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_irq_is_masked() &&
           !nx_arch_in_isr();
}
/** \brief Shared GPIOB belongs to the platform; I2C0 belongs to this receipt.
 */
static bool gated(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_PBEN) && (RCU_APB1EN & RCU_APB1EN_I2C0EN);
}
/** \brief Only an acquired but already locked route can prevent restoration. */
static bool locked(void) {
    return (GPIO_LOCK(GPIOB) & GPIO_LOCK_LKK) && (GPIO_LOCK(GPIOB) & PADS);
}
bool nx_gd32_i2c_route_ready(void) {
#if defined(NX_GD32_SMBUS_HOST)
    if (NVIC_GetEnableIRQ(I2C0_EV_IRQn) || NVIC_GetEnableIRQ(I2C0_ER_IRQn) ||
        NVIC_GetPendingIRQ(I2C0_EV_IRQn) || NVIC_GetPendingIRQ(I2C0_ER_IRQn) ||
        NVIC_GetActive(I2C0_EV_IRQn) || NVIC_GetActive(I2C0_ER_IRQn))
        return false;
#endif
    return gated() && !(RCU_APB1RST & RCU_APB1RST_I2C0RST) &&
           (GPIO_CTL(GPIOB) & FIELDS) == SELECTED_MODE &&
           (GPIO_OMODE(GPIOB) & PADS) == PADS &&
           (GPIO_OSPD(GPIOB) & FIELDS) == SELECTED_MODE &&
           (GPIO_PUD(GPIOB) & FIELDS) == 0U &&
           (GPIO_AFSEL0(GPIOB) & AF_FIELDS) == AF4_PADS;
}
bool nx_gd32_i2c_lines_high(void) {
    return (GPIO_ISTAT(GPIOB) & BUS_LINES) == BUS_LINES;
}
bool nx_gd32_i2c_outside_mmio(const void* data, size_t bytes) {
    return !nx_io_dispatch_overlap(data, bytes, (const void*)(uintptr_t)GPIOB,
                                   0x400U) &&
           !nx_io_dispatch_overlap(data, bytes,
                                   (const void*)(uintptr_t)RCU_BASE, 0x400U);
}
nx_result_t nx_gd32_i2c_admit(nx_gd32_i2c_t* port, uint32_t pclk,
                              uint32_t rate) {
    if (!port || pclk != 16000000U || rate != 100000U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (port->pclk_hz || (RCU_APB1EN & RCU_APB1EN_I2C0EN) ||
        (RCU_APB1RST & RCU_APB1RST_I2C0RST) ||
        NVIC_GetEnableIRQ(I2C0_EV_IRQn) || NVIC_GetActive(I2C0_EV_IRQn) ||
        NVIC_GetPendingIRQ(I2C0_EV_IRQn) || NVIC_GetEnableIRQ(I2C0_ER_IRQn) ||
        NVIC_GetActive(I2C0_ER_IRQn) || NVIC_GetPendingIRQ(I2C0_ER_IRQn))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_i2c_claim(nx_gd32_i2c_t* port, uint32_t pclk,
                              uint32_t rate) {
    nx_result_t result = nx_gd32_i2c_admit(port, pclk, rate);
    if (result != NX_SUCCESS)
        return result;
    if (!(RCU_AHB1EN & RCU_AHB1EN_PBEN))
        return NX_ERROR_STATE;
    if (locked())
        return NX_ERROR_BUSY;
    port->pclk_hz = pclk;
    port->fault = true;
    rcu_periph_clock_enable(RCU_I2C0);
    nx_arch_dsb();
    if (!gated() || !nx_gd32_i2c_reset())
        return NX_ERROR_IO;
    port->mode = GPIO_CTL(GPIOB) & FIELDS;
    port->route.f470.type = GPIO_OMODE(GPIOB) & PADS;
    port->route.f470.speed = GPIO_OSPD(GPIOB) & FIELDS;
    port->route.f470.pull = GPIO_PUD(GPIOB) & FIELDS;
    port->route.f470.af = GPIO_AFSEL0(GPIOB) & AF_FIELDS;
    port->pins_owned = true;
    gpio_output_options_set(GPIOB, GPIO_OTYPE_OD, GPIO_OSPEED_50MHZ, PADS);
    gpio_af_set(GPIOB, GPIO_AF_4, PADS);
    gpio_mode_set(GPIOB, GPIO_MODE_AF, GPIO_PUPD_NONE, PADS);
    nx_arch_dsb();
    return nx_gd32_i2c_route_ready() ? NX_SUCCESS : NX_ERROR_IO;
}
nx_result_t nx_gd32_i2c_prepare(nx_gd32_i2c_t* port, uint32_t pclk,
                                uint32_t rate) {
    const nx_result_t claimed = nx_gd32_i2c_claim(port, pclk, rate);
    if (claimed != NX_SUCCESS)
        return claimed;
    if (!nx_gd32_i2c_configure(pclk))
        return NX_ERROR_IO;
    port->ready = true;
    port->fault = false;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_i2c_close(nx_gd32_i2c_t* port) {
    if (!port)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!port->pclk_hz)
        return NX_SUCCESS;
    if (port->active)
        return NX_ERROR_BUSY;
    port->ready = false;
    if (port->pins_owned && !gated())
        return NX_ERROR_IO;
    if ((RCU_APB1EN & RCU_APB1EN_I2C0EN) && !nx_gd32_i2c_reset())
        return NX_ERROR_IO;
    if (port->pins_owned) {
        if (locked())
            return NX_ERROR_BUSY;
        gpio_mode_set(GPIOB, GPIO_MODE_INPUT, GPIO_PUPD_NONE, PADS);
        GPIO_AFSEL0(GPIOB) =
            (GPIO_AFSEL0(GPIOB) & ~AF_FIELDS) | port->route.f470.af;
        GPIO_OMODE(GPIOB) =
            (GPIO_OMODE(GPIOB) & ~(uint32_t)PADS) | port->route.f470.type;
        GPIO_OSPD(GPIOB) =
            (GPIO_OSPD(GPIOB) & ~FIELDS) | port->route.f470.speed;
        GPIO_PUD(GPIOB) = (GPIO_PUD(GPIOB) & ~FIELDS) | port->route.f470.pull;
        GPIO_CTL(GPIOB) = (GPIO_CTL(GPIOB) & ~FIELDS) | port->mode;
        nx_arch_dsb();
        if ((GPIO_CTL(GPIOB) & FIELDS) != port->mode ||
            (GPIO_AFSEL0(GPIOB) & AF_FIELDS) != port->route.f470.af ||
            (GPIO_OMODE(GPIOB) & PADS) != port->route.f470.type ||
            (GPIO_OSPD(GPIOB) & FIELDS) != port->route.f470.speed ||
            (GPIO_PUD(GPIOB) & FIELDS) != port->route.f470.pull)
            return NX_ERROR_IO;
        port->pins_owned = false;
    }
    rcu_periph_clock_disable(RCU_I2C0);
    nx_arch_dsb();
    if (RCU_APB1EN & RCU_APB1EN_I2C0EN)
        return NX_ERROR_IO;
    *port = (nx_gd32_i2c_t){0};
    return NX_SUCCESS;
}

#if defined(NX_GD32_SMBUS_HOST)
bool nx_gd32_smbus_alert_low(void) {
    return (GPIO_ISTAT(GPIOB) & GPIO_PIN_5) == 0U;
}
#endif
