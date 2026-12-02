/**
 * \file quad.c
 * \brief GD32F403 SPI0 with default AFIO routing and software CS on PA4.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "drivers/spi_quad/quad.h"
#include "dispatch_checks.h"
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"

#define CS GPIO_PIN_4
#define ALL_PADS                                                               \
    (GPIO_PIN_2 | GPIO_PIN_3 | CS | GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7)
/* PA7..PA2: IO0, IO1, SCK, CS, IO3, IO2. A floating input is 4,
 * 10 MHz AF push-pull is 9 and ordinary 10 MHz push-pull is 1. */
#define FIELDS       UINT32_C(0xffffff00)
#define DATA_FLOAT   UINT32_C(0x44914400)
#define SINGLE_DRIVE UINT32_C(0x94919900)
#define QUAD_DRIVE   UINT32_C(0x99919900)
#define ERRORS                                                                 \
    (SPI_STAT_CONFERR | SPI_STAT_RXORERR | SPI_STAT_FERR | SPI_STAT_CRCERR)
#define IDLE_MASK (SPI_STAT_TBE | SPI_STAT_TRANS)
#define CONTROL                                                                \
    (SPI_CTL0_MSTMOD | SPI_CTL0_SWNSSEN | SPI_CTL0_SWNSS | SPI_CTL0_SPIEN |    \
     SPI_PSC_8)

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool bank(void) {
    const uint32_t gates = RCU_APB2EN_PAEN | RCU_APB2EN_AFEN;
    return (RCU_APB2EN & gates) == gates &&
           !(RCU_APB2RST & (RCU_APB2RST_PARST | RCU_APB2RST_AFRST)) &&
           !(AFIO_PCF0 & AFIO_PCF0_SPI0_REMAP);
}
static bool unlocked(void) {
    return !(GPIO_LOCK(GPIOA) & GPIO_LOCK_LKK) ||
           !(GPIO_LOCK(GPIOA) & ALL_PADS);
}
static bool live(void) {
    return bank() && (RCU_APB2EN & RCU_APB2EN_SPI0EN) &&
           !(RCU_APB2RST & RCU_APB2RST_SPI0RST);
}
static bool cold(void) {
    return !SPI_CTL0(SPI0) && !SPI_CTL1(SPI0) && !SPI_QCTL(SPI0) &&
           !(SPI_I2SCTL(SPI0) & SPI_I2SCTL_I2SSEL) &&
           (SPI_STAT(SPI0) & (IDLE_MASK | SPI_STAT_RBNE | ERRORS)) ==
               SPI_STAT_TBE;
}
static bool reset(nx_gd_quad_t* owner) {
    if (!bank() || !(RCU_APB2EN & RCU_APB2EN_SPI0EN) ||
        ((RCU_APB2RST & RCU_APB2RST_SPI0RST) && !owner->resetting))
        return false;
    rcu_periph_reset_enable(RCU_SPI0RST);
    nx_arch_dsb();
    if (!(RCU_APB2RST & RCU_APB2RST_SPI0RST))
        return false;
    owner->resetting = true;
    rcu_periph_reset_disable(RCU_SPI0RST);
    nx_arch_dsb();
    if (!live())
        return false;
    owner->resetting = false;
    return cold();
}
static bool chip_select(bool high) {
    GPIO_BOP(GPIOA) = high ? CS : (CS << 16U);
    nx_arch_dsb();
    return ((GPIO_OCTL(GPIOA) & CS) != 0U) == high;
}
static bool set_pads(nx_gd_quad_t* owner, uint32_t nibbles) {
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    if ((GPIO_CTL0(GPIOA) & FIELDS) != owner->gpio.installed) {
        nx_arch_irq_restore(irq);
        return false;
    }
    GPIO_CTL0(GPIOA) = (GPIO_CTL0(GPIOA) & ~FIELDS) | nibbles;
    nx_arch_dsb();
    bool ok = (GPIO_CTL0(GPIOA) & FIELDS) == nibbles;
    if (ok)
        owner->gpio.installed = nibbles;
    nx_arch_irq_restore(irq);
    return ok;
}
static uint32_t modes_for(uint32_t mode) {
    if (mode == SPI_QCTL_QMOD)
        return QUAD_DRIVE;
    if (mode == SPI_QCTL_IO23_DRV)
        return SINGLE_DRIVE;
    return DATA_FLOAT;
}
static bool pins(void) {
    return unlocked() &&
           (GPIO_CTL0(GPIOA) & FIELDS) == modes_for(SPI_QCTL(SPI0));
}
static bool own_pads(const nx_gd_quad_t* p) {
    return unlocked() && (GPIO_CTL0(GPIOA) & FIELDS) == p->gpio.installed;
}
static bool input_pads(uint32_t value) {
    for (unsigned shift = 8; shift <= 28; shift += 4) {
        const uint32_t nibble = (value >> shift) & 15U;
        if (nibble != 0U && nibble != 4U && nibble != 8U)
            return false;
    }
    return true;
}
static bool direction(nx_gd_quad_t* p, uint32_t mode) {
    if (!own_pads(p))
        return false;
    if (mode == SPI_QCTL(SPI0) && pins())
        return true;
    /* Disconnect all data outputs before changing the SPI direction. */
    if (!set_pads(p, DATA_FLOAT))
        return false;
    SPI_QCTL(SPI0) = mode;
    nx_arch_dsb();
    return SPI_QCTL(SPI0) == mode &&
           (modes_for(mode) == DATA_FLOAT || set_pads(p, modes_for(mode)));
}
static bool withdraw_pads(nx_gd_quad_t* p) {
    return own_pads(p) && chip_select(true) && set_pads(p, DATA_FLOAT);
}
nx_result_t nx_gd_quad_prepare(nx_gd_quad_t* p, const nx_gd_quad_config_t* c) {
    if (!c || !p || c->registers != SPI0 || c->gpio != GPIOA ||
        c->clock_hz != 8000000U || c->max_hz != 1000000U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (p->config || !bank() || !unlocked() || !input_pads(GPIO_CTL0(GPIOA)) ||
        (RCU_APB2EN & RCU_APB2EN_SPI0EN) || (RCU_APB2RST & RCU_APB2RST_SPI0RST))
        return NX_ERROR_BUSY;
    p->config = c;
    rcu_periph_clock_enable(RCU_SPI0);
    nx_arch_dsb();
    if (!(RCU_APB2EN & RCU_APB2EN_SPI0EN))
        return NX_ERROR_IO;
    p->gate = true;
    if (!reset(p))
        return NX_ERROR_IO;
    p->mode = GPIO_CTL0(GPIOA) & FIELDS;
    p->gpio.installed = p->mode;
    p->output = GPIO_OCTL(GPIOA) & CS;
    p->pads = true;
    if (!chip_select(true) || !set_pads(p, DATA_FLOAT))
        return NX_ERROR_IO;
    p->ready = true;
    return NX_SUCCESS;
}
#define GD_QUAD_SPI         SPI0
#define GD_QUAD_GPIO        GPIOA
#define GD_QUAD_AFIO        AFIO
#define GD_QUAD_SINGLE_MODE SPI_QCTL_IO23_DRV
#include "gd_quad_impl.h"

nx_result_t nx_gd_quad_close(nx_gd_quad_t* p) {
    if (!p)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p->config)
        return NX_SUCCESS;
    if (p->active)
        return NX_ERROR_BUSY;
    if (p->resetting && !reset(p))
        return NX_ERROR_IO;
    if (p->pads) {
        if (!live() || !own_pads(p))
            return NX_ERROR_BUSY;
        if (!cold() || p->fault) {
            if (!quiesce(p))
                return NX_ERROR_IO;
            p->fault = false;
        }
        if (!set_pads(p, p->mode) || !chip_select(p->output != 0U))
            return NX_ERROR_IO;
        p->pads = false;
    }
    if (p->gate) {
        if (!reset(p))
            return NX_ERROR_IO;
        rcu_periph_clock_disable(RCU_SPI0);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_SPI0EN)
            return NX_ERROR_IO;
    }
    *p = (nx_gd_quad_t){0};
    return NX_SUCCESS;
}
