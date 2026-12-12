/**
 * \file timer_input.c
 * \brief Acquire cold input pads and TIMER3/4 without adopting foreign timers.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "timer_input.h"
bool nx_gd_timer_input_task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool bank(const nx_gd_timer_input_hw_t* h) {
    return (RCU_AHB1EN & h->bank_bit) && !(RCU_AHB1RST & h->bank_bit);
}
bool nx_gd_timer_input_live(const nx_gd_timer_input_hw_t* h) {
    return (RCU_APB1EN & h->apb_bit) && !(RCU_APB1RST & h->apb_bit);
}
bool nx_gd_timer_input_pads_live(const nx_gd_timer_input_hw_t* h) {
    return bank(h) &&
           (GPIO_CTL(h->gpio) & h->mode_mask) ==
               (h->mode_mask & UINT32_C(0xaaaaaaaa)) &&
           (GPIO_AFSEL0(h->gpio) & h->af_mask) == h->af_value &&
           !(GPIO_PUD(h->gpio) & h->mode_mask);
}
bool nx_gd_timer_input_quiet(IRQn_Type irq) {
    return !NVIC_GetEnableIRQ(irq) && !NVIC_GetPendingIRQ(irq) &&
           !NVIC_GetActive(irq);
}
static bool timer_cold(uint32_t t) {
    /* Reading an input CCR acknowledges its interrupt. Check input selection
     * and status before touching any capture register left behind by a peer. */
    if (TIMER_CTL0(t) || TIMER_CTL1(t) || TIMER_SMCFG(t) || TIMER_DMAINTEN(t) ||
        TIMER_INTF(t) || TIMER_CHCTL0(t) || TIMER_CHCTL1(t) || TIMER_CHCTL2(t))
        return false;
    return !(TIMER_PSC(t) | TIMER_CNT(t) | TIMER_CH0CV(t) | TIMER_CH1CV(t) |
             TIMER_CH2CV(t) | TIMER_CH3CV(t) | TIMER_DMACFG(t));
}
static bool locked(const nx_gd_timer_input_hw_t* h) {
    return (GPIO_LOCK(h->gpio) & GPIO_LOCK_LKK) &&
           (GPIO_LOCK(h->gpio) & h->pins);
}
static bool available(const nx_gd_timer_input_hw_t* h) {
    if (!bank(h) || locked(h))
        return false;
    for (unsigned i = 0U; i < 8U; ++i) {
        if (!(h->pins & (1U << i)))
            continue;
        const uint32_t mode = (GPIO_CTL(h->gpio) >> (2U * i)) & 3U;
        if (mode != GPIO_MODE_INPUT && mode != GPIO_MODE_ANALOG)
            return false;
    }
    return true;
}
static void replace(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
}
nx_result_t nx_gd_timer_input_acquire(nx_gd_timer_input_lease_t* p,
                                      const nx_gd_timer_input_hw_t* h) {
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_BUSY;
    if (p->hw || !available(h) || ((RCU_APB1EN | RCU_APB1RST) & h->apb_bit) ||
        !nx_gd_timer_input_quiet(h->irq))
        goto done;
    p->hw = h;
    p->gated = true;
    rcu_periph_clock_enable(h->gate);
    nx_arch_dsb();
    if (!nx_gd_timer_input_live(h)) {
        r = NX_ERROR_IO;
        goto done;
    }
    if (!timer_cold(h->registers))
        goto done;
    p->owned = true;
    p->pads = true;
    p->mode = GPIO_CTL(h->gpio) & h->mode_mask;
    p->pull = GPIO_PUD(h->gpio) & h->mode_mask;
    p->af = GPIO_AFSEL0(h->gpio) & h->af_mask;
    gpio_af_set(h->gpio, GPIO_AF_2, h->pins);
    gpio_mode_set(h->gpio, GPIO_MODE_AF, GPIO_PUPD_NONE, h->pins);
    nx_arch_dsb();
    r = nx_gd_timer_input_pads_live(h) ? NX_SUCCESS : NX_ERROR_IO;
done:
    nx_arch_irq_restore(mask);
    return r;
}
nx_result_t nx_gd_timer_input_vector(nx_gd_timer_input_lease_t* p,
                                     uint8_t priority) {
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    const IRQn_Type irq = p->hw->irq;
    nx_result_t r = NX_ERROR_BUSY;
    if (!nx_gd_timer_input_quiet(irq))
        goto done;
    p->previous_priority = (uint8_t)NVIC_GetPriority(irq);
    p->vector = true;
    NVIC_SetPriority(irq, priority);
    NVIC_EnableIRQ(irq);
    nx_arch_dsb();
    r = (NVIC_GetPriority(irq) == priority && NVIC_GetEnableIRQ(irq))
            ? NX_SUCCESS
            : NX_ERROR_IO;
done:
    nx_arch_irq_restore(mask);
    return r;
}
nx_result_t nx_gd_timer_input_unvector(nx_gd_timer_input_lease_t* p) {
    if (!p->vector)
        return NX_SUCCESS;
    const IRQn_Type irq = p->hw->irq;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_BUSY;
    if (NVIC_GetActive(irq))
        goto done;
    NVIC_DisableIRQ(irq);
    NVIC_ClearPendingIRQ(irq);
    NVIC_SetPriority(irq, p->previous_priority);
    nx_arch_dsb();
    if (!nx_gd_timer_input_quiet(irq) ||
        NVIC_GetPriority(irq) != p->previous_priority)
        goto done;
    p->vector = false;
    r = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return r;
}
static bool return_pads(nx_gd_timer_input_lease_t* p) {
    const nx_gd_timer_input_hw_t* h = p->hw;
    if (!bank(h) || locked(h))
        return false;
    for (unsigned i = 0U; i < 8U; ++i) {
        if (!(h->pins & (1U << i)))
            continue;
        const unsigned pos = 4U * i;
        const uint32_t actual = (GPIO_AFSEL0(h->gpio) >> pos) & 15U;
        if (actual != 2U && actual != ((p->af >> pos) & 15U))
            return false;
    }
    replace(&GPIO_CTL(h->gpio), h->mode_mask, p->mode);
    nx_arch_dsb();
    if ((GPIO_CTL(h->gpio) & h->mode_mask) != p->mode)
        return false;
    replace(&GPIO_AFSEL0(h->gpio), h->af_mask, p->af);
    replace(&GPIO_PUD(h->gpio), h->mode_mask, p->pull);
    nx_arch_dsb();
    return (GPIO_AFSEL0(h->gpio) & h->af_mask) == p->af &&
           (GPIO_PUD(h->gpio) & h->mode_mask) == p->pull;
}
nx_result_t nx_gd_timer_input_release(nx_gd_timer_input_lease_t* p) {
    const nx_gd_timer_input_hw_t* h = p->hw;
    if (!h)
        return NX_SUCCESS;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_IO;
    if (p->vector) {
        r = NX_ERROR_BUSY;
        goto done;
    }
    /* Confirm source withdrawal before releasing even the GPIO inputs. */
    if (p->owned && !p->resetting &&
        (!nx_gd_timer_input_live(h) || !nx_gd_timer_input_quiet(h->irq) ||
         (TIMER_CTL0(h->registers) & TIMER_CTL0_CEN) ||
         TIMER_DMAINTEN(h->registers) ||
         (TIMER_CHCTL2(h->registers) & UINT32_C(0x1111))))
        goto done;
    if (p->pads) {
        if (!return_pads(p))
            goto done;
        p->pads = false;
    }
    if (p->owned) {
        if (!p->resetting) {
            rcu_periph_reset_enable(h->reset);
            nx_arch_dsb();
            if (!(RCU_APB1RST & h->apb_bit))
                goto done;
            p->resetting = true;
        }
        rcu_periph_reset_disable(h->reset);
        nx_arch_dsb();
        if ((RCU_APB1RST & h->apb_bit) || !timer_cold(h->registers))
            goto done;
        p->owned = false;
        p->resetting = false;
    }
    if (p->gated) {
        rcu_periph_clock_disable(h->gate);
        nx_arch_dsb();
        if (RCU_APB1EN & h->apb_bit)
            goto done;
    }
    *p = (nx_gd_timer_input_lease_t){0};
    r = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return r;
}
