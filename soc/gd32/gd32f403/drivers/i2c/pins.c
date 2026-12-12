/**
 * \file            pins.c
 * \brief           GD32F403 I2C0 default AFIO route and clock ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "drivers/i2c/instance.h"
#include "gd32f403_gpio.h"
#include "gd32f403_i2c.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"

#define BUS_LINES (GPIO_PIN_6 | GPIO_PIN_7)
#if defined(NX_GD32_SMBUS_HOST)
#define PADS               (BUS_LINES | GPIO_PIN_5)
#define FIELDS             UINT32_C(0xfff00000)
#define AF_OPEN_DRAIN_2MHZ UINT32_C(0xeee00000)
bool nx_gd32_smbus_alert_low(void) {
    return (GPIO_ISTAT(GPIOB) & GPIO_PIN_5) == 0U;
}
#else
#define PADS               BUS_LINES
#define FIELDS             UINT32_C(0xff000000)
#define AF_OPEN_DRAIN_2MHZ UINT32_C(0xee000000)
#endif
#define BUS_GATES  (RCU_APB2EN_AFEN | RCU_APB2EN_PBEN)
#define BUS_RESETS (RCU_APB2RST_AFRST | RCU_APB2RST_PBRST)

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_irq_is_masked() &&
           !nx_arch_in_isr();
}
static bool irq_live(IRQn_Type irq) {
    return NVIC_GetEnableIRQ(irq) || NVIC_GetPendingIRQ(irq) ||
           NVIC_GetActive(irq);
}
static bool locked(void) {
    uint32_t lock = GPIO_LOCK(GPIOB);
    return (lock & GPIO_LOCK_LKK) && (lock & PADS);
}
static bool gates_ready(void) {
    return (RCU_APB2EN & BUS_GATES) == BUS_GATES &&
           (RCU_APB1EN & RCU_APB1EN_I2C0EN) && !(RCU_APB2RST & BUS_RESETS) &&
           !(RCU_APB1RST & RCU_APB1RST_I2C0RST);
}
bool nx_gd32_i2c_route_ready(void) {
    return gates_ready() && !(AFIO_PCF0 & AFIO_PCF0_I2C0_REMAP) &&
           (GPIO_CTL0(GPIOB) & FIELDS) == AF_OPEN_DRAIN_2MHZ &&
           !irq_live(I2C0_EV_IRQn) && !irq_live(I2C0_ER_IRQn);
}
bool nx_gd32_i2c_lines_high(void) {
    return (GPIO_ISTAT(GPIOB) & BUS_LINES) == BUS_LINES;
}
bool nx_gd32_i2c_outside_mmio(const void* data, size_t bytes) {
    return !nx_io_dispatch_overlap(data, bytes, (const void*)(uintptr_t)GPIOB,
                                   0x400U) &&
           !nx_io_dispatch_overlap(data, bytes,
                                   (const void*)(uintptr_t)AFIO_BASE, 0x400U) &&
           !nx_io_dispatch_overlap(data, bytes,
                                   (const void*)(uintptr_t)RCU_BASE, 0x400U);
}
nx_result_t nx_gd403_i2c_admit(nx_gd32_i2c_t* port, uint32_t pclk,
                               uint32_t rate) {
    if (!port || pclk != 8000000U || rate != 100000U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (port->pclk_hz || (RCU_APB1EN & RCU_APB1EN_I2C0EN) ||
        (RCU_APB2RST & BUS_RESETS) || (RCU_APB1RST & RCU_APB1RST_I2C0RST) ||
        irq_live(I2C0_EV_IRQn) || irq_live(I2C0_ER_IRQn))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}
nx_result_t nx_gd403_i2c_prepare(nx_gd32_i2c_t* port, uint32_t pclk,
                                 uint32_t rate) {
    nx_result_t admitted = nx_gd403_i2c_admit(port, pclk, rate);
    if (admitted != NX_SUCCESS)
        return admitted;
    port->pclk_hz = pclk;
    port->fault = true;
    port->route.f403.apb2_clocks = (uint32_t)BUS_GATES & ~RCU_APB2EN;
    rcu_periph_clock_enable(RCU_AF);
    rcu_periph_clock_enable(RCU_GPIOB);
    rcu_periph_clock_enable(RCU_I2C0);
    nx_arch_dsb();
    if (!gates_ready())
        return NX_ERROR_IO;
    /* Expose the gated registers before claiming reset or changing pins. */
    bool occupied = locked() || (AFIO_PCF0 & AFIO_PCF0_I2C0_REMAP) ||
                    I2C_CTL0(I2C0) || I2C_CTL1(I2C0) ||
                    (I2C_STAT1(I2C0) & I2C_STAT1_MASTER);
#if defined(NX_GD32_SMBUS_HOST)
    /* A disabled target may retain either of its own addresses while the
     * APB gate is off. A host cannot reset another owner's configuration. */
    occupied = occupied || I2C_SADDR0(I2C0) != 0U || I2C_SADDR1(I2C0) != 0U;
#endif
    if (occupied) {
        nx_result_t released = nx_gd403_i2c_close(port);
        return released == NX_SUCCESS ? NX_ERROR_BUSY : released;
    }
    port->route.f403.controller = true;
    if (!nx_gd32_i2c_reset())
        return NX_ERROR_IO;
    port->mode = GPIO_CTL0(GPIOB) & FIELDS;
    port->pins_owned = true;
    gpio_init(GPIOB, GPIO_MODE_AF_OD, GPIO_OSPEED_2MHZ, PADS);
    nx_arch_dsb();
    if (!nx_gd32_i2c_route_ready() || !nx_gd32_i2c_configure(pclk))
        return NX_ERROR_IO;
    port->ready = true;
    port->fault = false;
    return NX_SUCCESS;
}
nx_result_t nx_gd403_i2c_close(nx_gd32_i2c_t* port) {
    if (!port)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!port->pclk_hz)
        return NX_SUCCESS;
    if (port->active || irq_live(I2C0_EV_IRQn) || irq_live(I2C0_ER_IRQn))
        return NX_ERROR_BUSY;
    port->ready = false;
    if (port->route.f403.controller) {
        if (!gates_ready() || !nx_gd32_i2c_reset())
            return NX_ERROR_IO;
        port->route.f403.controller = false;
    }
    if (port->pins_owned) {
        if ((RCU_APB2EN & BUS_GATES) != BUS_GATES || (RCU_APB2RST & BUS_RESETS))
            return NX_ERROR_IO;
        if (locked())
            return NX_ERROR_BUSY;
        GPIO_CTL0(GPIOB) = (GPIO_CTL0(GPIOB) & ~FIELDS) | port->mode;
        nx_arch_dsb();
        if ((GPIO_CTL0(GPIOB) & FIELDS) != port->mode)
            return NX_ERROR_IO;
        port->pins_owned = false;
    }
    rcu_periph_clock_disable(RCU_I2C0);
    if (port->route.f403.apb2_clocks & RCU_APB2EN_PBEN)
        rcu_periph_clock_disable(RCU_GPIOB);
    if (port->route.f403.apb2_clocks & RCU_APB2EN_AFEN)
        rcu_periph_clock_disable(RCU_AF);
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_I2C0EN) ||
        (RCU_APB2EN & port->route.f403.apb2_clocks))
        return NX_ERROR_IO;
    *port = (nx_gd32_i2c_t){0};
    return NX_SUCCESS;
}
