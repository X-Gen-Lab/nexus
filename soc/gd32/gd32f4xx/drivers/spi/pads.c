/**
 * \file pads.c
 * \brief F470 SPI0 and SPI1 AF5 default pads and saved GPIO bank fields.
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd_spi.h"
#include "gd_spi_device.h"
#include "nexus/arch/arch.h"
static uint32_t pad_mask(const nx_gd32_spi_config_t* c) {
    return 15U << c->cs;
}
static uint32_t field_mask(const nx_gd32_spi_config_t* c) {
    return 255U << (2U * c->cs);
}
static volatile uint32_t* af(const nx_gd32_spi_config_t* c) {
    return c->cs == 4U ? &GPIO_AFSEL0(c->gpio) : &GPIO_AFSEL1(c->gpio);
}
#define AF_MASK UINT32_C(0xfff00000)
#define AF5     UINT32_C(0x55500000)
static bool unlocked(const nx_gd32_spi_config_t* c) {
    return !(GPIO_LOCK(c->gpio) & GPIO_LOCK_LKK) ||
           !(GPIO_LOCK(c->gpio) & pad_mask(c));
}
bool nx_gd_spi_bank(const nx_gd32_spi_config_t* c) {
    uint32_t mask = c->registers == SPI0 ? (uint32_t)RCU_AHB1EN_PAEN
                                         : (uint32_t)RCU_AHB1EN_PBEN;
    return (RCU_AHB1EN & mask) && !(RCU_AHB1RST & mask);
}
bool nx_gd_spi_pads_available(const nx_gd32_spi_config_t* c) {
    return !(GPIO_CTL(c->gpio) & field_mask(c)) && unlocked(c);
}
static bool update(volatile uint32_t* r, uint32_t mask, uint32_t value) {
    nx_arch_irq_state_t irq = nx_arch_irq_save();
    *r = (*r & ~mask) | value;
    nx_arch_dsb();
    bool ok = (*r & mask) == value;
    nx_arch_irq_restore(irq);
    return ok;
}
static bool matches(uint32_t actual, uint32_t mask, uint32_t installed,
                    uint32_t saved) {
    actual &= mask;
    return actual == installed || actual == saved;
}
bool nx_gd_spi_pads_current(const nx_gd32_spi_t* p) {
    const nx_gd32_spi_config_t* c = p->config;
    uint32_t gpio = c->gpio, m = field_mask(c), s = 2U * c->cs;
    return unlocked(c) && (GPIO_CTL(gpio) & m) == (UINT32_C(0xa9) << s) &&
           (*af(c) & AF_MASK) == AF5 && !(GPIO_OMODE(gpio) & pad_mask(c)) &&
           !(GPIO_PUD(gpio) & m) &&
           (GPIO_OSPD(gpio) & m) == (UINT32_C(0xaa) << s);
}
bool nx_gd_spi_pads_install(nx_gd32_spi_t* p) {
    const nx_gd32_spi_config_t* c = p->config;
    uint32_t gpio = c->gpio, m = field_mask(c), s = 2U * c->cs;
    p->mode = GPIO_CTL(gpio) & m;
    p->pull = GPIO_PUD(gpio) & m;
    p->type = GPIO_OMODE(gpio) & pad_mask(c);
    p->speed = GPIO_OSPD(gpio) & m;
    p->af = *af(c) & AF_MASK;
    p->output = GPIO_OCTL(gpio) & (1U << c->cs);
    p->pins_owned = true;
    return nx_gd_spi_cs(c, true) &&
           update(&GPIO_OMODE(gpio), pad_mask(c), 0U) &&
           update(&GPIO_PUD(gpio), m, 0U) &&
           update(&GPIO_OSPD(gpio), m, UINT32_C(0xaa) << s) &&
           update(af(c), AF_MASK, AF5) &&
           update(&GPIO_CTL(gpio), m, UINT32_C(0xa9) << s);
}
bool nx_gd_spi_pads_restore(nx_gd32_spi_t* p) {
    const nx_gd32_spi_config_t* c = p->config;
    uint32_t gpio = c->gpio, m = field_mask(c), s = 2U * c->cs;
    if (!unlocked(c) ||
        !matches(GPIO_CTL(gpio), m, UINT32_C(0xa9) << s, p->mode) ||
        !matches(*af(c), AF_MASK, AF5, p->af) ||
        !matches(GPIO_OSPD(gpio), m, UINT32_C(0xaa) << s, p->speed) ||
        !matches(GPIO_PUD(gpio), m, 0, p->pull) ||
        !matches(GPIO_OMODE(gpio), pad_mask(c), 0, p->type))
        return false;
    return update(&GPIO_CTL(gpio), m, p->mode) &&
           nx_gd_spi_cs(c, p->output != 0U) && update(af(c), AF_MASK, p->af) &&
           update(&GPIO_OSPD(gpio), m, p->speed) &&
           update(&GPIO_PUD(gpio), m, p->pull) &&
           update(&GPIO_OMODE(gpio), pad_mask(c), p->type);
}
