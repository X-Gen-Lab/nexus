/**
 * \file device.c
 * \brief GD32F470 crystal-clocked internal full-speed peripheral
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "device.h"
#include "drv_usb_regs.h"
#include "gd32f4xx_provider.h"
#include "system/pll240.h"
#include <stddef.h>

_Static_assert(
    USBFS_BASE == USBFS_REG_BASE && USBFS_IRQn == 67 &&
        USB_REG_OFFSET_DEV == 0x800 && USB_REG_OFFSET_EP_IN == 0x900 &&
        USB_REG_OFFSET_EP_OUT == 0xb00 && USB_DATA_FIFO_OFFSET == 0x1000 &&
        offsetof(usb_gr, GINTF) == 0x14 && offsetof(usb_gr, GRSTATP) == 0x20 &&
        offsetof(usb_gr, GCCFG) == 0x38 && offsetof(usb_dr, DCFG) == 0 &&
        offsetof(usb_dr, DCTL) == 4 && offsetof(usb_dr, DAEPINTEN) == 0x1c &&
        GINTF_IEPIF == (1U << 18) && GINTF_OEPIF == (1U << 19) &&
        DIEPINTEN_TFEN == 1U && DOEPINTEN_STPFEN == 8U &&
        USBFS_MAX_EP_COUNT == 4 && USBFS_MAX_FIFO_WORDLEN == 320 &&
        USBFS_MAX_PACKET_SIZE == 64 && DCFG_DAR == (0x7fU << 4) &&
        DIEPINTF_TF == 1U && DOEPINTF_TF == 1U && DOEPINTF_STPF == 8U &&
        GRSTCTL_DMAIDL == (1U << 31),
    "GD32F470 FS register contract");
#ifndef NX_GD32_USB_BASE
#define NX_GD32_USB_BASE USBFS_BASE
#endif
#define PADS       (GPIO_PIN_11 | GPIO_PIN_12)
#define FIELDS     ((3U << 22) | (3U << 24))
#define AF_FIELDS  (GPIO_AFSEL1_SEL11 | GPIO_AFSEL1_SEL12)
#define AF10       ((10U << 12) | (10U << 16))
#define OUTPUT     ((2U << 22) | (2U << 24))
#define GREG(name) ((uint32_t)offsetof(usb_gr, name))
#define DREG(name) ((uint32_t)(USB_REG_OFFSET_DEV + offsetof(usb_dr, name)))
#define PHY        (GCCFG_PWRON | GCCFG_VBUSIG)
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool irq_used(void) {
    return NVIC_GetEnableIRQ(USBFS_IRQn) || NVIC_GetPendingIRQ(USBFS_IRQn) ||
           NVIC_GetActive(USBFS_IRQn);
}
static bool source(void) {
    return nx_gd32_pll240_ready() && nx_gd32_system_ready() &&
           !(RCU_ADDCTL & (RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_PLL48MSEL)) &&
           !(RCU_AHB2RST & RCU_AHB2RST_USBFSRST);
}
bool nx_gd32_usbfs_accessible(void) {
    return source() && (RCU_AHB2EN & RCU_AHB2EN_USBFSEN) &&
           !(NX_USB_READ(NX_GD32_USB_BASE, GREG(GINTF)) & GINTF_COPM);
}
static bool gpio_accessible(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_PAEN) && !(RCU_AHB1RST & RCU_AHB1RST_PARST);
}
static bool locked(void) {
    return (GPIO_LOCK(GPIOA) & GPIO_LOCK_LKK) && (GPIO_LOCK(GPIOA) & PADS);
}
static nx_result_t validate(const void* context) {
    const nx_gd32_usbfs_owner_t* o = context;
    return o && o->gate && nx_gd32_usbfs_accessible() && gpio_accessible() &&
                   (GPIO_OMODE(GPIOA) & PADS) == 0U &&
                   (GPIO_PUD(GPIOA) & FIELDS) == 0U &&
                   (GPIO_OSPD(GPIOA) & FIELDS) == OUTPUT &&
                   (GPIO_CTL(GPIOA) & FIELDS) == OUTPUT &&
                   (GPIO_AFSEL1(GPIOA) & AF_FIELDS) == AF10
               ? NX_SUCCESS
               : NX_ERROR_STATE;
}
static nx_result_t retain(void* context) {
    nx_gd32_usbfs_owner_t* o = context;
    nx_result_t r = validate(o);
    if (r != NX_SUCCESS)
        return r;
    if (o->retained)
        return NX_ERROR_BUSY;
    o->retained = true;
    return NX_SUCCESS;
}
static nx_result_t release(void* context) {
    nx_gd32_usbfs_owner_t* o = context;
    if (!o || !o->retained)
        return NX_ERROR_STATE;
    o->retained = false;
    return NX_SUCCESS;
}
static const nx_usb_clock_ops_t clock_ops = {retain, release, validate, NULL};
static void masked(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
}
static bool pads_match(const nx_gd32_usbfs_owner_t* o) {
    return (GPIO_CTL(GPIOA) & FIELDS) == o->pin_mode &&
           (GPIO_OMODE(GPIOA) & PADS) == o->pin_type &&
           (GPIO_PUD(GPIOA) & FIELDS) == o->pin_pull &&
           (GPIO_OSPD(GPIOA) & FIELDS) == o->pin_speed &&
           (GPIO_AFSEL1(GPIOA) & AF_FIELDS) == o->pin_af;
}
static bool reg_bits(uintptr_t base, uint32_t offset, uint32_t mask,
                     uint32_t value, uint32_t attempts) {
    while (attempts-- != 0U)
        if ((NX_USB_READ(base, offset) & mask) == value)
            return true;
    return false;
}
/* The independent platform timer is live before the PHY starts. A stopped
 * time source cannot turn a settle deadline into an unbounded busy loop. */
static nx_result_t settle(nx_time_us_t end, uint32_t minimum) {
    nx_time_us_t now = nx_time_now_us(), until;
    if (nx_deadline_finite_after(now, minimum + 1U, &until) != NX_SUCCESS ||
        until >= end)
        return NX_ERROR_TIMEOUT;
    for (uint32_t spin = 0; spin < 8000000U; spin++) {
        nx_time_us_t next = nx_time_now_us();
        if (next < now || next >= end)
            return NX_ERROR_TIMEOUT;
        if (next >= until)
            return source() ? NX_SUCCESS : NX_ERROR_STATE;
        now = next;
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t nx_gd32_usbfs_phy_start(nx_usb_controller_t* c) {
    uintptr_t base = c->registers;
    nx_gd32_usbfs_owner_t* o = c->clock.context;
    nx_time_us_t end;
    if (nx_deadline_finite_after(nx_time_now_us(), o->clock_timeout_us, &end) !=
        NX_SUCCESS)
        return NX_ERROR_TIMEOUT;
    NX_USB_WRITE(base, GREG(GUSBCS),
                 NX_USB_READ(base, GREG(GUSBCS)) | GUSBCS_EMBPHY);
    if (!reg_bits(base, GREG(GRSTCTL), GRSTCTL_DMAIDL, GRSTCTL_DMAIDL,
                  c->poll_limit))
        return NX_ERROR_BUSY;
    NX_USB_WRITE(base, GREG(GRSTCTL), GRSTCTL_CSRST);
    if (!reg_bits(base, GREG(GRSTCTL), GRSTCTL_CSRST, 0, c->poll_limit))
        return NX_ERROR_IO;
    /* SPL drv_usb_core.c waits at least 3 PHY clocks after reset. */
    nx_result_t r = settle(end, 3U);
    if (r != NX_SUCCESS)
        return r;
    if (NX_USB_READ(base, GREG(GINTF)) & GINTF_COPM)
        return NX_ERROR_BUSY;
    NX_USB_WRITE(base, DREG(DCTL), NX_USB_READ(base, DREG(DCTL)) | DCTL_SD);
    if (!(NX_USB_READ(base, DREG(DCTL)) & DCTL_SD))
        return NX_ERROR_IO;
    NX_USB_WRITE(base, GREG(GCCFG), PHY);
    if ((NX_USB_READ(base, GREG(GCCFG)) &
         (PHY | GCCFG_VBUSBCEN | GCCFG_VBUSACEN)) != PHY)
        return NX_ERROR_IO;
    r = settle(end, 20016U);
    if (r != NX_SUCCESS)
        return r;
    uint32_t force = (NX_USB_READ(base, GREG(GUSBCS)) &
                      ~(uint32_t)(GUSBCS_FHM | GUSBCS_UTT)) |
                     GUSBCS_FDM | (5U << 10);
    NX_USB_WRITE(base, GREG(GUSBCS), force);
    r = settle(end, 25020U);
    if (r != NX_SUCCESS)
        return r;
    if ((NX_USB_READ(base, GREG(GUSBCS)) &
         (GUSBCS_FDM | GUSBCS_FHM | GUSBCS_UTT)) != (GUSBCS_FDM | (5U << 10)) ||
        (NX_USB_READ(base, GREG(GINTF)) & GINTF_COPM))
        return NX_ERROR_STATE;
    NX_USB_WRITE(base, DREG(DCTL), DCTL_SD);
    if (!(NX_USB_READ(base, DREG(DCTL)) & DCTL_SD))
        return NX_ERROR_IO;
    const uint32_t commands[] = {GRSTCTL_TXFF | (16U << 6), GRSTCTL_RXFF};
    for (size_t i = 0; i < 2; i++) {
        NX_USB_WRITE(base, GREG(GRSTCTL), commands[i]);
        if (!reg_bits(base, GREG(GRSTCTL), GRSTCTL_TXFF | GRSTCTL_RXFF, 0,
                      c->poll_limit))
            return NX_ERROR_IO;
        r = settle(end, 1U);
        if (r != NX_SUCCESS)
            return r;
    }
    return NX_SUCCESS;
}
nx_result_t nx_gd32_usbfs_configure(nx_usb_controller_t* c,
                                    const nx_gd32_usbfs_config_t* f,
                                    nx_gd32_usbfs_owner_t* o) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!c || !f || !o ||
        (f->endpoint_count != 2U && f->endpoint_count != 4U &&
         f->endpoint_count != 5U) ||
        !f->endpoints || !f->plan || !f->events ||
        f->clock_timeout_us < 46000U ||
        f->irq_policy.external_irq_count != 91U ||
        f->irq_policy.priority_bits != __NVIC_PRIO_BITS ||
        f->irq_policy.kernel != NX_IRQ_KERNEL_NONE)
        return NX_ERROR_INVALID;
    if (o->gate || o->gpio_gate || o->pins || o->retained ||
        c->snapshot.started || irq_used() ||
        (RCU_AHB2EN & RCU_AHB2EN_USBFSEN) || (RCU_AHB1RST & RCU_AHB1RST_PARST))
        return NX_ERROR_BUSY;
    if (!source())
        return NX_ERROR_STATE;
    uint32_t directions = 0U;
    for (size_t i = 0; i < f->endpoint_count; ++i) {
        const nx_usb_endpoint_config_t* ep = &f->plan[i];
        if (ep->number > 2U || !ep->max_packet || ep->max_packet > 64U ||
            (ep->number == 0U && (ep->transfer != NX_USB_PROFILE_CONTROL ||
                                  ep->max_packet != 64U)) ||
            (ep->number == 1U &&
             (ep->transfer != NX_USB_PROFILE_BULK || ep->max_packet < 8U ||
              (ep->max_packet & (ep->max_packet - 1U)) != 0U)) ||
            (ep->number == 2U &&
             (!ep->in || ep->transfer != NX_USB_PROFILE_INTERRUPT)))
            return NX_ERROR_INVALID;
        uint32_t bit = 1U << (2U * ep->number + (ep->in ? 1U : 0U));
        if (directions & bit)
            return NX_ERROR_INVALID;
        directions |= bit;
    }
    if (directions != 0x03U && directions != 0x0fU && directions != 0x2fU)
        return NX_ERROR_INVALID;
    for (size_t i = 0; i < f->endpoint_count; ++i) {
        const nx_usb_endpoint_config_t* ep = &f->plan[i];
        f->endpoints[i] = (nx_usb_endpoint_t){.number = ep->number,
                                              .in = ep->in,
                                              .transfer = ep->transfer,
                                              .max_packet = ep->max_packet,
                                              .fifo_start = ep->fifo_start,
                                              .fifo_words = ep->fifo_words};
    }
    *c = (nx_usb_controller_t){
        .registers = NX_GD32_USB_BASE,
        .clock = {&clock_ops, o, sizeof(*o)},
        .endpoints = f->endpoints,
        .endpoint_count = f->endpoint_count,
        .capacity = f->capacity,
        .events = f->events,
        .irq_policy = f->irq_policy,
        .poll_limit = f->poll_limit,
        .drain_timeout_us = f->drain_timeout_us,
        .rx_fifo_words = f->rx_fifo_words,
        .core = NX_USB_CORE_FS,
        .turnaround = 5,
        .irq = {.irq_number = USBFS_IRQn,
                .priority = f->priority,
                .priority_group = (uint8_t)NVIC_GetPriorityGrouping()}};
    nx_result_t r = nx_usb_controller_plan_validate(c);
    if (r != NX_SUCCESS)
        return r;
    o->clock_timeout_us = f->clock_timeout_us;
    o->gpio_gate = !(RCU_AHB1EN & RCU_AHB1EN_PAEN);
    o->gate = true;
    rcu_periph_clock_enable(RCU_GPIOA);
    rcu_periph_clock_enable(RCU_USBFS);
    nx_arch_dsb();
    if (!(RCU_AHB1EN & RCU_AHB1EN_PAEN) || !(RCU_AHB2EN & RCU_AHB2EN_USBFSEN))
        return NX_ERROR_IO;
    if (!nx_gd32_usbfs_accessible() || locked() ||
        NX_USB_READ(c->registers, GREG(GAHBCS)) &
            (GAHBCS_DMAEN | GAHBCS_GINTEN) ||
        NX_USB_READ(c->registers, GREG(GINTEN)) ||
        NX_USB_READ(c->registers, GREG(GCCFG)) & GCCFG_PWRON)
        return NX_ERROR_BUSY;
    o->pin_mode = GPIO_CTL(GPIOA) & FIELDS;
    o->pin_type = GPIO_OMODE(GPIOA) & PADS;
    o->pin_pull = GPIO_PUD(GPIOA) & FIELDS;
    o->pin_speed = GPIO_OSPD(GPIOA) & FIELDS;
    o->pin_af = GPIO_AFSEL1(GPIOA) & AF_FIELDS;
    o->pins = true;
    o->phy = true;
    o->previous_priority = (uint8_t)NVIC_GetPriority(USBFS_IRQn);
    o->priority_owned = true;
    masked(&GPIO_PUD(GPIOA), FIELDS, 0);
    masked(&GPIO_OMODE(GPIOA), PADS, 0);
    masked(&GPIO_OSPD(GPIOA), FIELDS, OUTPUT);
    masked(&GPIO_AFSEL1(GPIOA), AF_FIELDS, AF10);
    masked(&GPIO_CTL(GPIOA), FIELDS, OUTPUT);
    nx_arch_dsb();
    return nx_usb_controller_initialize(c);
}
nx_result_t nx_gd32_usbfs_close(nx_usb_controller_t* c,
                                nx_gd32_usbfs_owner_t* o) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!c || !o)
        return NX_ERROR_INVALID;
    if (o->gate && (c->registers != NX_GD32_USB_BASE || c->clock.context != o))
        return NX_ERROR_STATE;
    if (o->retained) {
        if (!nx_gd32_usbfs_accessible())
            return NX_ERROR_BUSY;
        nx_result_t r = nx_usb_fs_device_ops.stop(c);
        if (r != NX_SUCCESS)
            return r;
    }
    if (o->phy) {
        if (!nx_gd32_usbfs_accessible() || irq_used())
            return NX_ERROR_BUSY;
        NX_USB_WRITE(c->registers, DREG(DCTL),
                     NX_USB_READ(c->registers, DREG(DCTL)) | DCTL_SD);
        if (!(NX_USB_READ(c->registers, DREG(DCTL)) & DCTL_SD))
            return NX_ERROR_BUSY;
        NX_USB_WRITE(c->registers, GREG(GCCFG),
                     NX_USB_READ(c->registers, GREG(GCCFG)) & ~(uint32_t)PHY);
        nx_arch_dsb();
        if (NX_USB_READ(c->registers, GREG(GCCFG)) & PHY)
            return NX_ERROR_BUSY;
        o->phy = false;
    }
    if (o->priority_owned) {
        if (irq_used())
            return NX_ERROR_BUSY;
        NVIC_SetPriority(USBFS_IRQn, o->previous_priority);
        nx_arch_dsb();
        if (NVIC_GetPriority(USBFS_IRQn) != o->previous_priority)
            return NX_ERROR_BUSY;
        o->priority_owned = false;
    }
    if (o->pins) {
        if (!gpio_accessible() || locked())
            return NX_ERROR_BUSY;
        masked(&GPIO_CTL(GPIOA), FIELDS, 0);
        masked(&GPIO_OMODE(GPIOA), PADS, o->pin_type);
        masked(&GPIO_OSPD(GPIOA), FIELDS, o->pin_speed);
        masked(&GPIO_PUD(GPIOA), FIELDS, o->pin_pull);
        masked(&GPIO_AFSEL1(GPIOA), AF_FIELDS, o->pin_af);
        masked(&GPIO_CTL(GPIOA), FIELDS, o->pin_mode);
        nx_arch_dsb();
        if (!pads_match(o))
            return NX_ERROR_BUSY;
        o->pins = false;
    }
    if (o->gate) {
        if (RCU_AHB2RST & RCU_AHB2RST_USBFSRST)
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_USBFS);
        nx_arch_dsb();
        if (RCU_AHB2EN & RCU_AHB2EN_USBFSEN)
            return NX_ERROR_BUSY;
        o->gate = false;
    }
    if (o->gpio_gate) {
        if (RCU_AHB1RST & RCU_AHB1RST_PARST)
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_GPIOA);
        nx_arch_dsb();
        if (RCU_AHB1EN & RCU_AHB1EN_PAEN)
            return NX_ERROR_BUSY;
        o->gpio_gate = false;
    }
    return NX_SUCCESS;
}
