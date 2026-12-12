/**
 * \file pads.c
 * \brief F403 AFIO default SPI routes, push-pull SCK/MOSI and floating MISO.
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd_spi.h"
#include "gd_spi_device.h"
#include "nexus/arch/arch.h"
static volatile uint32_t* field(const nx_gd32_spi_config_t* c) {
    return c->cs == 4U ? &GPIO_CTL0(c->gpio) : &GPIO_CTL1(c->gpio);
}
/* The CS, SCK, MISO and MOSI pins occupy nibbles 4..7 in either half. */
#define FIELDS UINT32_C(0xffff0000)
#define ROUTED UINT32_C(0x94910000)
static bool unlocked(const nx_gd32_spi_config_t* c) {
    return !(GPIO_LOCK(c->gpio) & GPIO_LOCK_LKK) ||
           !(GPIO_LOCK(c->gpio) & (15U << c->cs));
}
bool nx_gd_spi_bank(const nx_gd32_spi_config_t* c) {
    uint32_t mask = c->registers == SPI0
                        ? (uint32_t)(RCU_APB2EN_PAEN | RCU_APB2EN_AFEN)
                        : (uint32_t)RCU_APB2EN_PBEN;
    return (RCU_APB2EN & mask) == mask && !(RCU_APB2RST & mask) &&
           (c->registers != SPI0 || !(AFIO_PCF0 & AFIO_PCF0_SPI0_REMAP));
}
bool nx_gd_spi_pads_available(const nx_gd32_spi_config_t* c) {
    uint32_t pins = *field(c);
    for (unsigned n = 16; n < 32; n += 4U) {
        const unsigned mode = (pins >> n) & 15U;
        if (mode != 0U && mode != 4U && mode != 8U)
            return false;
    }
    return unlocked(c);
}
static bool update(const nx_gd32_spi_config_t* c, uint32_t mode) {
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    *field(c) = (*field(c) & ~FIELDS) | mode;
    nx_arch_dsb();
    bool ok = (*field(c) & FIELDS) == mode;
    nx_arch_irq_restore(irq);
    return ok;
}
bool nx_gd_spi_pads_current(const nx_gd32_spi_t* p) {
    return unlocked(p->config) && (*field(p->config) & FIELDS) == ROUTED;
}
bool nx_gd_spi_pads_install(nx_gd32_spi_t* p) {
    const nx_gd32_spi_config_t* c = p->config;
    p->mode = *field(c) & FIELDS;
    p->output = GPIO_OCTL(c->gpio) & (1U << c->cs);
    p->pins_owned = true;
    return nx_gd_spi_cs(c, true) && update(c, ROUTED);
}
bool nx_gd_spi_pads_restore(nx_gd32_spi_t* p) {
    const nx_gd32_spi_config_t* c = p->config;
    if (!unlocked(c) ||
        (!nx_gd_spi_pads_current(p) && (*field(c) & FIELDS) != p->mode))
        return false;
    return update(c, p->mode) && nx_gd_spi_cs(c, p->output != 0U);
}
