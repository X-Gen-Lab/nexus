/**
 * \file hs_io.c
 * \brief GD32F470 fixed-role USBFS/USBHS pads and shared wake domain
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "hs_io.h"
#include "gd32f4xx_exti.h"
#include "gd32f4xx_provider.h"
#include "system/pll240.h"
static const uint32_t banks[] = {GPIOA, GPIOB, GPIOC};
static const rcu_periph_enum bank_clocks[] = {RCU_GPIOA, RCU_GPIOB, RCU_GPIOC};
static const uint16_t ulpi_pins[] = {GPIO_PIN_3 | GPIO_PIN_5,
                                     GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_5 |
                                         GPIO_PIN_10 | GPIO_PIN_11 |
                                         GPIO_PIN_12 | GPIO_PIN_13,
                                     GPIO_PIN_0 | GPIO_PIN_2 | GPIO_PIN_3};
typedef struct {
    uint32_t pins, fields, mode, speed, afmask[2], af[2];
} gpio_plan_t;
static gpio_plan_t plan(uint8_t core, unsigned bank) {
    bool ulpi = core == NX_USB_CORE_HS_ULPI;
    gpio_plan_t p = {0};
    if (ulpi)
        p.pins = ulpi_pins[bank];
    else if (core == NX_USB_CORE_FS && bank == 0)
        p.pins = GPIO_PIN_11 | GPIO_PIN_12;
    else if (core == NX_USB_CORE_HS_INTERNAL_FS && bank == 1)
        p.pins = GPIO_PIN_14 | GPIO_PIN_15;
    for (unsigned pin = 0; pin < 16U; pin++) {
        if (!(p.pins & (1U << pin)))
            continue;
        p.fields |= 3U << (2U * pin);
        p.mode |= 2U << (2U * pin);
        p.speed |= (ulpi ? 3U : 2U) << (2U * pin);
        unsigned half = pin / 8U, shift = 4U * (pin % 8U);
        p.afmask[half] |= 15U << shift;
        p.af[half] |= (core == NX_USB_CORE_HS_INTERNAL_FS ? 12U : 10U) << shift;
    }
    return p;
}
static void field(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
}
static bool gpio_up(unsigned bank) {
    return (RCU_AHB1EN & (1U << bank)) && !(RCU_AHB1RST & (1U << bank));
}
static bool bank_matches(unsigned bank, const gpio_plan_t* p,
                         const nx_gd32_usbhs_gpio_t* v) {
    uint32_t g = banks[bank];
    return gpio_up(bank) && (GPIO_CTL(g) & p->fields) == v->mode &&
           (GPIO_PUD(g) & p->fields) == v->pull &&
           (GPIO_OSPD(g) & p->fields) == v->speed &&
           (GPIO_OMODE(g) & p->pins) == v->type &&
           (GPIO_AFSEL0(g) & p->afmask[0]) == v->af[0] &&
           (GPIO_AFSEL1(g) & p->afmask[1]) == v->af[1];
}
static nx_result_t pin_values(unsigned bank, const gpio_plan_t* p,
                              const nx_gd32_usbhs_gpio_t* v) {
    uint32_t g = banks[bank];
    if (!gpio_up(bank) ||
        ((GPIO_LOCK(g) & GPIO_LOCK_LKK) && (GPIO_LOCK(g) & p->pins)))
        return NX_ERROR_BUSY;
    field(&GPIO_CTL(g), p->fields, 0);
    field(&GPIO_OMODE(g), p->pins, v->type);
    field(&GPIO_PUD(g), p->fields, v->pull);
    field(&GPIO_OSPD(g), p->fields, v->speed);
    field(&GPIO_AFSEL0(g), p->afmask[0], v->af[0]);
    field(&GPIO_AFSEL1(g), p->afmask[1], v->af[1]);
    field(&GPIO_CTL(g), p->fields, v->mode);
    nx_arch_dsb();
    return bank_matches(bank, p, v) ? NX_SUCCESS : NX_ERROR_IO;
}
static nx_gd32_usbhs_gpio_t desired(const gpio_plan_t* p) {
    return (nx_gd32_usbhs_gpio_t){
        .mode = p->mode, .speed = p->speed, .af = {p->af[0], p->af[1]}};
}
nx_result_t nx_gd32_otg_pins_claim(nx_gd32_usbhs_owner_t* o) {
    for (unsigned b = 0; b < 3; b++) {
        gpio_plan_t p = plan(o->core, b);
        if (!p.pins)
            continue;
        nx_gd32_usbhs_gpio_t* s = &o->gpio[b];
        uint32_t g = banks[b];
        if (RCU_AHB1RST & (1U << b))
            return NX_ERROR_BUSY;
        s->gate = !(RCU_AHB1EN & (1U << b));
        rcu_periph_clock_enable(bank_clocks[b]);
        nx_arch_dsb();
        if (!gpio_up(b) ||
            ((GPIO_LOCK(g) & GPIO_LOCK_LKK) && (GPIO_LOCK(g) & p.pins)))
            return NX_ERROR_BUSY;
        s->mode = GPIO_CTL(g) & p.fields;
        s->type = GPIO_OMODE(g) & p.pins;
        s->speed = GPIO_OSPD(g) & p.fields;
        s->pull = GPIO_PUD(g) & p.fields;
        s->af[0] = GPIO_AFSEL0(g) & p.afmask[0];
        s->af[1] = GPIO_AFSEL1(g) & p.afmask[1];
        s->claimed = true;
        nx_gd32_usbhs_gpio_t target = desired(&p);
        nx_result_t r = pin_values(b, &p, &target);
        if (r != NX_SUCCESS)
            return r;
    }
    return NX_SUCCESS;
}
static bool core_reset(uint8_t core) {
    return core == NX_USB_CORE_FS ? (RCU_AHB2RST & RCU_AHB2RST_USBFSRST) != 0
                                  : (RCU_AHB1RST & RCU_AHB1RST_USBHSRST) != 0;
}
bool nx_gd32_otg_clock_ok(uint8_t core) {
    return nx_gd32_pll240_ready() && nx_gd32_system_ready() &&
           !core_reset(core) &&
           (core == NX_USB_CORE_HS_ULPI ||
            !(RCU_ADDCTL & (RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_PLL48MSEL)));
}
/* A reset transition may make COPM transient. RCU still proves whether
 * an AHB read may take place, independently of either role register bank. */
bool nx_gd32_otg_gates(uint8_t core) {
    if (core == NX_USB_CORE_FS)
        return (RCU_AHB2EN & RCU_AHB2EN_USBFSEN) && !core_reset(core);
    uint32_t required =
        RCU_AHB1EN_USBHSEN |
        (core == NX_USB_CORE_HS_ULPI ? RCU_AHB1EN_USBHSULPIEN : 0U);
    return (RCU_AHB1EN & required) == required &&
           !(RCU_AHB1RST & RCU_AHB1RST_USBHSRST);
}
/* UM Rev3.5 table 6-3: wake is separate from the normal packet IRQ. */
static bool irq_used(IRQn_Type irq) {
    return NVIC_GetEnableIRQ(irq) || NVIC_GetPendingIRQ(irq) ||
           NVIC_GetActive(irq);
}
bool nx_gd32_otg_wake_used(uint8_t core) {
    bool fs = core == NX_USB_CORE_FS;
    return irq_used(fs ? USBFS_WKUP_IRQn : USBHS_WKUP_IRQn) ||
           ((EXTI_INTEN | EXTI_EVEN | EXTI_RTEN | EXTI_FTEN | EXTI_PD) &
            (fs ? EXTI_18 : EXTI_20));
}
bool nx_gd32_otg_irq_used(uint8_t core) {
    return nx_gd32_otg_wake_used(core) ||
           (core == NX_USB_CORE_FS
                ? irq_used(USBFS_IRQn)
                : irq_used(USBHS_IRQn) || irq_used(USBHS_EP1_In_IRQn) ||
                      irq_used(USBHS_EP1_Out_IRQn));
}

bool nx_gd32_otg_pins_live(const nx_gd32_usbhs_owner_t* o) {
    for (unsigned b = 0; b < 3; b++) {
        gpio_plan_t p = plan(o->core, b);
        if (!p.pins)
            continue;
        nx_gd32_usbhs_gpio_t target = desired(&p);
        if (!o->gpio[b].claimed || !bank_matches(b, &p, &target))
            return false;
    }
    return true;
}

nx_result_t nx_gd32_otg_pins_release(nx_gd32_usbhs_owner_t* o) {
    for (unsigned i = 3; i > 0; i--) {
        unsigned b = i - 1U;
        nx_gd32_usbhs_gpio_t* s = &o->gpio[b];
        gpio_plan_t p = plan(o->core, b);
        if (s->claimed) {
            nx_result_t r = pin_values(b, &p, s);
            if (r != NX_SUCCESS)
                return r;
            s->claimed = false;
        }
        if (s->gate) {
            if (RCU_AHB1RST & (1U << b))
                return NX_ERROR_BUSY;
            rcu_periph_clock_disable(bank_clocks[b]);
            nx_arch_dsb();
            if (RCU_AHB1EN & (1U << b))
                return NX_ERROR_BUSY;
            s->gate = false;
        }
    }
    return NX_SUCCESS;
}
