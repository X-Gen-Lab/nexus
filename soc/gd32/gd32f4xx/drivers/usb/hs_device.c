/**
 * \file hs_device.c
 * \brief Fixed-role USBHS device with internal FS or external ULPI PHY
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "hs_device.h"
#include "drv_usb_regs.h"
#include "gd32f4xx_provider.h"
#include "hs_io.h"
#include "system/pll240.h"
#include <stddef.h>
_Static_assert(USBHS_BASE == USBHS_REG_BASE && USBHS_IRQn == 77 &&
                   USBHS_MAX_EP_COUNT == 6 && USBHS_MAX_CHANNEL_COUNT == 12 &&
                   USBHS_MAX_FIFO_WORDLEN == 1280 &&
                   RCU_AHB1EN_USBHSEN == (1U << 29) &&
                   RCU_AHB1EN_USBHSULPIEN == (1U << 30),
               "GD32F470 USBHS geometry");
#ifndef NX_GD32_USBHS_BASE
#define NX_GD32_USBHS_BASE USBHS_BASE
#endif
#define GLOBAL(name) ((uint32_t)offsetof(usb_gr, name))
#define DEVICE(name) ((uint32_t)(USB_REG_OFFSET_DEV + offsetof(usb_dr, name)))
bool nx_gd32_usbhs_clocked(const nx_usb_controller_t* c) {
    return c && nx_gd32_otg_gates(c->core) && nx_gd32_otg_clock_ok(c->core);
}
bool nx_gd32_usbhs_accessible(const nx_usb_controller_t* c) {
    if (!nx_gd32_usbhs_clocked(c))
        return false;
    uint32_t role = NX_USB_READ(c->registers, GLOBAL(GINTF));
    return nx_gd32_otg_gates(c->core) && !(role & GINTF_COPM);
}
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static nx_result_t validate(const void* context) {
    const nx_gd32_usbhs_owner_t* o = context;
    if (!o || !o->gate || !nx_gd32_otg_gates(o->core) ||
        !nx_gd32_otg_clock_ok(o->core) ||
        (NX_USB_READ(NX_GD32_USBHS_BASE, GLOBAL(GINTF)) & GINTF_COPM) ||
        (o->session &&
         !(NX_USB_READ(NX_GD32_USBHS_BASE, GLOBAL(GOTGCS)) & GOTGCS_BSV)))
        return NX_ERROR_STATE;
    return nx_gd32_otg_pins_live(o) ? NX_SUCCESS : NX_ERROR_STATE;
}
static nx_result_t retain(void* context) {
    nx_gd32_usbhs_owner_t* o = context;
    nx_result_t r = validate(o);
    if (r != NX_SUCCESS)
        return r;
    if (o->retained)
        return NX_ERROR_BUSY;
    o->retained = true;
    return NX_SUCCESS;
}
static nx_result_t release(void* context) {
    nx_gd32_usbhs_owner_t* o = context;
    if (!o || !o->retained)
        return NX_ERROR_STATE;
    o->retained = false;
    return NX_SUCCESS;
}
static const nx_usb_clock_ops_t ops = {retain, release, validate, NULL};
static bool reg_match(nx_usb_controller_t* c, uint32_t offset, uint32_t mask,
                      uint32_t value) {
    for (uint32_t n = 0; n < c->poll_limit; n++) {
        if (!nx_gd32_otg_gates(c->core))
            return false;
        uint32_t observed = NX_USB_READ(c->registers, offset);
        if (!nx_gd32_otg_gates(c->core))
            return false;
        if ((observed & mask) == value)
            return true;
    }
    return false;
}
static nx_result_t elapsed(nx_usb_controller_t* c, nx_time_us_t end,
                           uint32_t us) {
    nx_time_us_t now = nx_time_now_us(), goal;
    if (nx_deadline_finite_after(now, us + 1U, &goal) != NX_SUCCESS ||
        goal >= end)
        return NX_ERROR_TIMEOUT;
    for (uint32_t n = 0; n < 8000000U; n++) {
        nx_time_us_t next = nx_time_now_us();
        if (!nx_gd32_otg_gates(c->core))
            return NX_ERROR_STATE;
        if (next < now || next >= end)
            return NX_ERROR_TIMEOUT;
        if (next >= goal)
            return nx_gd32_otg_clock_ok(c->core) ? NX_SUCCESS : NX_ERROR_STATE;
        now = next;
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t nx_gd32_usbhs_phy_start(nx_usb_controller_t* c) {
    nx_gd32_usbhs_owner_t* o = c->clock.context;
    uintptr_t base = c->registers;
    nx_time_us_t end;
    if (nx_deadline_finite_after(nx_time_now_us(), o->timeout, &end) !=
        NX_SUCCESS)
        return NX_ERROR_TIMEOUT;
    bool ulpi = c->core == NX_USB_CORE_HS_ULPI;
    if (!nx_gd32_usbhs_clocked(c))
        return NX_ERROR_STATE;
    uint32_t usb = NX_USB_READ(base, GLOBAL(GUSBCS)) &
                   ~(uint32_t)(GUSBCS_EMBPHY | GUSBCS_ULPIEOI | GUSBCS_ULPIEVD |
                               GUSBCS_FHM | GUSBCS_FDM);
    NX_USB_WRITE(base, GLOBAL(GCCFG), 0U);
    NX_USB_WRITE(base, GLOBAL(GUSBCS), usb | (ulpi ? 0U : GUSBCS_EMBPHY));
    if (!reg_match(c, GLOBAL(GUSBCS), GUSBCS_EMBPHY,
                   ulpi ? 0U : GUSBCS_EMBPHY) ||
        !reg_match(c, GLOBAL(GRSTCTL), GRSTCTL_DMAIDL, GRSTCTL_DMAIDL))
        return NX_ERROR_BUSY;
    NX_USB_WRITE(base, GLOBAL(GRSTCTL), GRSTCTL_CSRST);
    if (!reg_match(c, GLOBAL(GRSTCTL), GRSTCTL_CSRST, 0))
        return NX_ERROR_IO;
    nx_result_t r = elapsed(c, end, 3);
    if (r != NX_SUCCESS)
        return r;
    if (!nx_gd32_usbhs_accessible(c))
        return NX_ERROR_BUSY;
    NX_USB_WRITE(base, DEVICE(DCTL), NX_USB_READ(base, DEVICE(DCTL)) | DCTL_SD);
    if (!reg_match(c, DEVICE(DCTL), DCTL_SD, DCTL_SD))
        return NX_ERROR_IO;
    uint32_t phy = ulpi ? 0U : GCCFG_PWRON | GCCFG_VBUSIG;
    NX_USB_WRITE(base, GLOBAL(GCCFG), phy);
    if (!reg_match(c, GLOBAL(GCCFG),
                   GCCFG_PWRON | GCCFG_VBUSIG | GCCFG_VBUSBCEN | GCCFG_VBUSACEN,
                   phy))
        return NX_ERROR_IO;
    if (!ulpi) {
        r = elapsed(c, end, 20016);
        if (r != NX_SUCCESS)
            return r;
    }
    usb = (NX_USB_READ(base, GLOBAL(GUSBCS)) &
           ~(uint32_t)(GUSBCS_FHM | GUSBCS_UTT)) |
          GUSBCS_FDM | ((uint32_t)c->turnaround << 10U);
    NX_USB_WRITE(base, GLOBAL(GUSBCS), usb);
    r = elapsed(c, end, 25020);
    if (r != NX_SUCCESS)
        return r;
    if (!reg_match(c, GLOBAL(GUSBCS), GUSBCS_FDM | GUSBCS_FHM | GUSBCS_UTT,
                   GUSBCS_FDM | ((uint32_t)c->turnaround << 10U)) ||
        !nx_gd32_usbhs_accessible(c))
        return NX_ERROR_STATE;
    if (ulpi && !reg_match(c, GLOBAL(GOTGCS), GOTGCS_BSV, GOTGCS_BSV))
        return NX_ERROR_STATE;
    o->session = ulpi;
    const uint32_t commands[] = {GRSTCTL_TXFF | (16U << 6), GRSTCTL_RXFF};
    for (unsigned i = 0; i < 2; i++) {
        NX_USB_WRITE(base, GLOBAL(GRSTCTL), commands[i]);
        if (!reg_match(c, GLOBAL(GRSTCTL), GRSTCTL_TXFF | GRSTCTL_RXFF, 0))
            return NX_ERROR_IO;
        r = elapsed(c, end, 1);
        if (r != NX_SUCCESS)
            return r;
    }
    return NX_SUCCESS;
}
nx_result_t nx_gd32_usbhs_configure(nx_usb_controller_t* c,
                                    const nx_gd32_usbhs_config_t* cfg,
                                    nx_gd32_usbhs_owner_t* o) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!c || !cfg || !o)
        return NX_ERROR_INVALID;
    bool ulpi = cfg->core == NX_USB_CORE_HS_ULPI;
    const nx_gd32_usbfs_config_t* f = &cfg->packets;
    if ((!ulpi && cfg->core != NX_USB_CORE_HS_INTERNAL_FS) ||
        cfg->vbus_sensing != ulpi ||
        cfg->ulpi_clock_hz != (ulpi ? 60000000U : 0U) || !f->endpoints ||
        !f->plan || !f->events ||
        (f->endpoint_count != 2U && f->endpoint_count != 5U) ||
        f->clock_timeout_us < 46000U ||
        f->irq_policy.external_irq_count != 91U ||
        f->irq_policy.priority_bits != __NVIC_PRIO_BITS ||
        f->irq_policy.kernel != NX_IRQ_KERNEL_NONE)
        return NX_ERROR_INVALID;
    if (o->gate || o->phy || o->retained || c->snapshot.started ||
        nx_gd32_otg_irq_used(cfg->core) ||
        (RCU_AHB1EN & (RCU_AHB1EN_USBHSEN | RCU_AHB1EN_USBHSULPIEN)))
        return NX_ERROR_BUSY;
    for (unsigned b = 0; b < 3; b++)
        if (o->gpio[b].claimed || o->gpio[b].gate)
            return NX_ERROR_BUSY;
    if (!nx_gd32_otg_clock_ok(cfg->core))
        return NX_ERROR_STATE;
    uint32_t directions = 0U;
    for (size_t i = 0; i < f->endpoint_count; i++) {
        const nx_usb_endpoint_config_t* e = &f->plan[i];
        if (e->number > 2U || !e->max_packet ||
            e->max_packet > (ulpi ? 1024U : 64U) ||
            (!e->number &&
             (e->transfer != NX_USB_PROFILE_CONTROL || e->max_packet != 64U)) ||
            (e->number == 1U &&
             (e->transfer != NX_USB_PROFILE_BULK ||
              (ulpi ? e->max_packet != 512U
                    : e->max_packet < 8U ||
                          (e->max_packet & (e->max_packet - 1U))))) ||
            (e->number == 2U &&
             (!e->in || e->transfer != NX_USB_PROFILE_INTERRUPT)))
            return NX_ERROR_INVALID;
        uint32_t bit = 1U << (2U * e->number + (e->in ? 1U : 0U));
        if (directions & bit)
            return NX_ERROR_INVALID;
        directions |= bit;
    }
    if (directions != 3U && directions != 0x2fU)
        return NX_ERROR_INVALID;
    for (size_t i = 0; i < f->endpoint_count; i++) {
        const nx_usb_endpoint_config_t* e = &f->plan[i];
        f->endpoints[i] = (nx_usb_endpoint_t){.number = e->number,
                                              .in = e->in,
                                              .transfer = e->transfer,
                                              .max_packet = e->max_packet,
                                              .fifo_start = e->fifo_start,
                                              .fifo_words = e->fifo_words};
    }
    *c = (nx_usb_controller_t){
        .registers = NX_GD32_USBHS_BASE,
        .clock = {&ops, o, sizeof(*o)},
        .endpoints = f->endpoints,
        .endpoint_count = f->endpoint_count,
        .events = f->events,
        .capacity = f->capacity,
        .irq_policy = f->irq_policy,
        .poll_limit = f->poll_limit,
        .drain_timeout_us = f->drain_timeout_us,
        .rx_fifo_words = f->rx_fifo_words,
        .core = cfg->core,
        .vbus_sensing = ulpi,
        .turnaround = ulpi ? 9U : 5U,
        .irq = {.irq_number = USBHS_IRQn,
                .priority = f->priority,
                .priority_group = (uint8_t)NVIC_GetPriorityGrouping()}};
    nx_result_t r = nx_usb_controller_plan_validate(c);
    if (r != NX_SUCCESS)
        return r;
    o->core = cfg->core;
    o->timeout = f->clock_timeout_us;
    r = nx_gd32_otg_pins_claim(o);
    if (r != NX_SUCCESS)
        return r;
    o->gate = true;
    rcu_periph_clock_enable(RCU_USBHS);
    if (ulpi) {
        o->ulpi_gate = true;
        rcu_periph_clock_enable(RCU_USBHSULPI);
    }
    nx_arch_dsb();
    if (!nx_gd32_usbhs_accessible(c) ||
        NX_USB_READ(c->registers, GLOBAL(GAHBCS)) &
            (GAHBCS_DMAEN | GAHBCS_GINTEN) ||
        NX_USB_READ(c->registers, GLOBAL(GINTEN)) ||
        NX_USB_READ(c->registers, GLOBAL(GCCFG)) &
            (GCCFG_PWRON | GCCFG_VBUSBCEN | GCCFG_VBUSACEN))
        return NX_ERROR_BUSY;
    o->old_priority = (uint8_t)NVIC_GetPriority(USBHS_IRQn);
    o->priority = true;
    NVIC_SetPriority(USBHS_IRQn, f->priority);
    nx_arch_dsb();
    if (NVIC_GetPriority(USBHS_IRQn) != f->priority)
        return NX_ERROR_IO;
    o->phy = true;
    r = nx_usb_controller_initialize(c);
    return r == NX_SUCCESS ? validate(o) : r;
}
nx_result_t nx_gd32_usbhs_close(nx_usb_controller_t* c,
                                nx_gd32_usbhs_owner_t* o) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!c || !o)
        return NX_ERROR_INVALID;
    if (c->clock.context != o || c->registers != NX_GD32_USBHS_BASE) {
        if (o->gate || o->phy || o->retained || o->priority)
            return NX_ERROR_STATE;
        for (unsigned b = 0; b < 3; b++)
            if (o->gpio[b].claimed || o->gpio[b].gate)
                return NX_ERROR_STATE;
        return NX_SUCCESS;
    }
    if ((o->gate || o->ulpi_gate) && nx_gd32_otg_wake_used(o->core))
        return NX_ERROR_BUSY;
    if (o->retained) {
        if (!nx_gd32_usbhs_accessible(c))
            return NX_ERROR_BUSY;
        nx_result_t r = nx_usb_fs_device_ops.stop(c);
        if (r != NX_SUCCESS)
            return r;
    }
    if (o->phy) {
        if (nx_gd32_otg_irq_used(o->core) || !nx_gd32_usbhs_accessible(c))
            return NX_ERROR_BUSY;
        NX_USB_WRITE(c->registers, DEVICE(DCTL),
                     NX_USB_READ(c->registers, DEVICE(DCTL)) | DCTL_SD);
        if (!reg_match(c, DEVICE(DCTL), DCTL_SD, DCTL_SD))
            return NX_ERROR_BUSY;
        NX_USB_WRITE(c->registers, GLOBAL(GCCFG), 0U);
        if (!reg_match(c, GLOBAL(GCCFG),
                       GCCFG_PWRON | GCCFG_VBUSIG | GCCFG_VBUSACEN |
                           GCCFG_VBUSBCEN,
                       0))
            return NX_ERROR_BUSY;
        o->phy = false;
        o->session = false;
    }
    if (o->priority) {
        if (nx_gd32_otg_irq_used(o->core))
            return NX_ERROR_BUSY;
        NVIC_SetPriority(USBHS_IRQn, o->old_priority);
        nx_arch_dsb();
        if (NVIC_GetPriority(USBHS_IRQn) != o->old_priority)
            return NX_ERROR_BUSY;
        o->priority = false;
    }
    if (o->ulpi_gate || o->gate) {
        if (nx_gd32_otg_irq_used(o->core) ||
            (RCU_AHB1RST & RCU_AHB1RST_USBHSRST))
            return NX_ERROR_BUSY;
        if (o->ulpi_gate) {
            rcu_periph_clock_disable(RCU_USBHSULPI);
            nx_arch_dsb();
            if (RCU_AHB1EN & RCU_AHB1EN_USBHSULPIEN)
                return NX_ERROR_BUSY;
            o->ulpi_gate = false;
        }
        if (o->gate) {
            rcu_periph_clock_disable(RCU_USBHS);
            nx_arch_dsb();
            if (RCU_AHB1EN & RCU_AHB1EN_USBHSEN)
                return NX_ERROR_BUSY;
            o->gate = false;
        }
    }
    return nx_gd32_otg_pins_release(o);
}
