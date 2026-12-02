/**
 * \file advanced_pwm.c
 * \brief One exclusive TIMER0 complementary pair with software-latched BRKIN.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "drivers/advanced_pwm/advanced_pwm.h"
#include "dispatch_checks.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"

#define PAIR_IRQ TIMER0_BRK_TIMER8_IRQn
#include "layout.h"
#define TIMER_HZ UINT32_C(16000000)
#ifndef NX_GD_PAIR_ACK
#define NX_GD_PAIR_ACK(flags) timer_interrupt_flag_clear(TIMER0, (flags))
#endif

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool bank(void) {
    return (RCU_AHB1EN & GPIO_GATE) && !(RCU_AHB1RST & GPIO_RESET);
}
static bool live(void) {
    return (RCU_APB2EN & RCU_APB2EN_TIMER0EN) &&
           !(RCU_APB2RST & RCU_APB2RST_TIMER0RST);
}
static bool peer_irq(void) {
    return (RCU_APB2EN & RCU_APB2EN_TIMER8EN) &&
           (TIMER_DMAINTEN(TIMER8) & UINT32_C(0xff));
}
static void replace(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
}
static bool gate(bool on) {
    if (on)
        rcu_periph_clock_enable(RCU_TIMER0);
    else
        rcu_periph_clock_disable(RCU_TIMER0);
    nx_arch_dsb();
    return ((RCU_APB2EN & RCU_APB2EN_TIMER0EN) != 0U) == on;
}
static bool cold(void) {
    /* Input capture registers clear pending edges on read. Inspect their mode
     * before reading the channel values of a previously gated timer. */
    if (TIMER_CTL0(TIMER0) || TIMER_CTL1(TIMER0) || TIMER_SMCFG(TIMER0) ||
        TIMER_DMAINTEN(TIMER0) || TIMER_INTF(TIMER0) || TIMER_CHCTL0(TIMER0) ||
        TIMER_CHCTL1(TIMER0) || TIMER_CHCTL2(TIMER0))
        return false;
    return !(TIMER_CCHP(TIMER0) | TIMER_DMACFG(TIMER0) | TIMER_CREP(TIMER0) |
             TIMER_PSC(TIMER0) | TIMER_CH0CV(TIMER0) | TIMER_CH1CV(TIMER0) |
             TIMER_CH2CV(TIMER0) | TIMER_CH3CV(TIMER0) | TIMER_CNT(TIMER0)) &&
           (TIMER_CAR(TIMER0) == UINT16_MAX || TIMER_CAR(TIMER0) == 0U);
}
/* CKDIV is fixed at one. These are units of the timer input clock, independent
 * of PSC. */
static bool encode_deadtime(uint32_t n, uint32_t* code) {
    if (n <= 127U)
        *code = n;
    else if (n <= 254U && !(n % 2U))
        *code = 128U + n / 2U - 64U;
    else if (n >= 256U && n <= 504U && !(n % 8U))
        *code = 192U + n / 8U - 32U;
    else if (n >= 512U && n <= 1008U && !(n % 16U))
        *code = 224U + n / 16U - 32U;
    else
        return false;
    return true;
}
static bool input(const nx_gd_pair_t* p) {
    return ((GPIO_ISTAT(PAIR_GPIO) & BREAK_PIN) != 0U) ==
           p->config->active_high;
}
static uint32_t latch(const nx_gd_pair_config_t* c) {
    return (c->idle_high ? MAINS : 0U) |
           (c->idle_complement_high ? COMPLEMENTS : 0U);
}
static uint32_t pad_modes(bool attached) {
    return (GPIO_MODE_AF << (2U * BREAK_INDEX)) |
           ((OUTPUT_MODES & UINT32_C(0x55555555)) *
            (attached ? GPIO_MODE_AF : GPIO_MODE_OUTPUT));
}
static bool pads_at(const nx_gd_pair_t* p, bool attached) {
    return bank() && (GPIO_CTL(PAIR_GPIO) & MODES) == pad_modes(attached) &&
           (GPIO_AFSEL0(PAIR_GPIO) & AF0) == (AF0 & AF1_BITS) &&
           (GPIO_AFSEL1(PAIR_GPIO) & AF1) == (AF1 & AF1_BITS) &&
           (GPIO_PUD(PAIR_GPIO) & MODES) ==
               ((p->config->active_high ? GPIO_PUPD_PULLUP : GPIO_PUPD_PULLDOWN)
                << (2U * BREAK_INDEX)) &&
           !(GPIO_OMODE(PAIR_GPIO) & OUTPUTS) &&
           (GPIO_OCTL(PAIR_GPIO) & OUTPUTS) == latch(p->config);
}
/* A failed write may still have its pre-acquisition value. Refuse a mux now
 * pointing at a third peripheral, including during a cleanup retry. */
static bool known_mux(const nx_gd_pair_t* p) {
    for (unsigned i = 0U; i < 16U; ++i) {
        if (!(PADS & (1U << i)))
            continue;
        const unsigned shift = (i % 8U) * 4U;
        const uint32_t actual =
            ((i < 8U ? GPIO_AFSEL0(PAIR_GPIO) : GPIO_AFSEL1(PAIR_GPIO)) >>
             shift) &
            15U;
        const uint32_t saved =
            ((i < 8U ? p->saved_af0 : p->saved_af1) >> shift) & 15U;
        if (actual != 1U && actual != saved)
            return false;
    }
    return true;
}
static bool available_pads(void) {
    if (!bank() ||
        ((GPIO_LOCK(PAIR_GPIO) & GPIO_LOCK_LKK) &&
         (GPIO_LOCK(PAIR_GPIO) & PADS)) ||
        (GPIO_OMODE(PAIR_GPIO) & OUTPUTS))
        return false;
    for (unsigned i = 0U; i < 16U; ++i) {
        if (!(PADS & (1U << i)))
            continue;
        uint32_t mode = (GPIO_CTL(PAIR_GPIO) >> (2U * i)) & 3U;
        if (mode != GPIO_MODE_INPUT && mode != GPIO_MODE_ANALOG)
            return false;
    }
    return true;
}
static bool acquire_pads(nx_gd_pair_t* p) {
    p->saved_mode = GPIO_CTL(PAIR_GPIO) & MODES;
    p->saved_pull = GPIO_PUD(PAIR_GPIO) & MODES;
    p->saved_latch = GPIO_OCTL(PAIR_GPIO) & OUTPUTS;
    p->saved_af0 = GPIO_AFSEL0(PAIR_GPIO) & AF0;
    p->saved_af1 = GPIO_AFSEL1(PAIR_GPIO) & AF1;
    p->pads = true;
    replace(&GPIO_OCTL(PAIR_GPIO), OUTPUTS, latch(p->config));
    gpio_af_set(PAIR_GPIO, GPIO_AF_1, PADS);
    gpio_mode_set(PAIR_GPIO, GPIO_MODE_AF,
                  p->config->active_high ? GPIO_PUPD_PULLUP
                                         : GPIO_PUPD_PULLDOWN,
                  BREAK_PIN);
    gpio_mode_set(PAIR_GPIO, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, OUTPUTS);
    nx_arch_dsb();
    return pads_at(p, false);
}
static bool restore_pads(nx_gd_pair_t* p) {
    if (!bank() || ((GPIO_LOCK(PAIR_GPIO) & GPIO_LOCK_LKK) &&
                    (GPIO_LOCK(PAIR_GPIO) & PADS)))
        return false;
    replace(&GPIO_CTL(PAIR_GPIO), MODES, p->saved_mode);
    nx_arch_dsb();
    if ((GPIO_CTL(PAIR_GPIO) & MODES) != p->saved_mode)
        return false;
    replace(&GPIO_OCTL(PAIR_GPIO), OUTPUTS, p->saved_latch);
    replace(&GPIO_PUD(PAIR_GPIO), MODES, p->saved_pull);
    replace(&GPIO_AFSEL0(PAIR_GPIO), AF0, p->saved_af0);
    replace(&GPIO_AFSEL1(PAIR_GPIO), AF1, p->saved_af1);
    nx_arch_dsb();
    return (GPIO_OCTL(PAIR_GPIO) & OUTPUTS) == p->saved_latch &&
           (GPIO_PUD(PAIR_GPIO) & MODES) == p->saved_pull &&
           (GPIO_AFSEL0(PAIR_GPIO) & AF0) == p->saved_af0 &&
           (GPIO_AFSEL1(PAIR_GPIO) & AF1) == p->saved_af1;
}
static bool base(const nx_gd_pair_t* p) {
    return p && p->ready && bank() && live() && !peer_irq() &&
           TIMER_PSC(TIMER0) == TIMER_HZ / p->config->tick_hz - 1U &&
           TIMER_CAR(TIMER0) == p->config->period_ticks - 1U &&
           TIMER_CH0CV(TIMER0) == p->duty &&
           (TIMER_CCHP(TIMER0) & ~TIMER_CCHP_POEN) == p->protection &&
           (TIMER_CTL0(TIMER0) & ~TIMER_CTL0_CEN) == TIMER_CTL0_ARSE &&
           TIMER_CTL1(TIMER0) == p->idle && TIMER_SMCFG(TIMER0) == 0U &&
           TIMER_CREP(TIMER0) == 0U && TIMER_CHCTL0(TIMER0) == CHANNEL_MODE0 &&
           TIMER_CHCTL1(TIMER0) == CHANNEL_MODE1 &&
           !(TIMER_DMAINTEN(TIMER0) & ~TIMER_DMAINTEN_BRKIE);
}
/* Leave BRKIF latched until explicit task recovery, even for a short pulse. */
static void observe(nx_gd_pair_t* p) {
    if (input(p) || (TIMER_INTF(TIMER0) & TIMER_INTF_BRKIF)) {
        p->fault = true;
        timer_primary_output_config(TIMER0, DISABLE);
        timer_interrupt_disable(TIMER0, TIMER_INT_BRK);
        nx_arch_dsb();
    }
}
void nx_gd_pair_irq(nx_gd_pair_t* p) {
    if (p && p->ready && live() && bank() &&
        (TIMER_DMAINTEN(TIMER0) & TIMER_DMAINTEN_BRKIE) &&
        (TIMER_INTF(TIMER0) & TIMER_INTF_BRKIF))
        observe(p);
}
nx_result_t nx_gd_pair_prepare(nx_gd_pair_t* p, const nx_gd_pair_config_t* c) {
    uint32_t code;
    if (!p || !c || !c->tick_hz || TIMER_HZ % c->tick_hz ||
        TIMER_HZ / c->tick_hz > 65536U || c->period_ticks < 2U ||
        c->period_ticks > UINT16_MAX || c->priority >= 16U ||
        !encode_deadtime(c->deadtime_ticks, &code))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_BUSY;
    if (p->config || !available_pads() || (RCU_APB2EN & RCU_APB2EN_TIMER0EN) ||
        (RCU_APB2RST & RCU_APB2RST_TIMER0RST) || peer_irq() ||
        NVIC_GetEnableIRQ(PAIR_IRQ) || NVIC_GetActive(PAIR_IRQ) ||
        NVIC_GetPendingIRQ(PAIR_IRQ))
        goto done;
    p->config = c;
    p->gate = true;
    r = NX_ERROR_IO;
    if (!gate(true))
        goto done;
    if (!cold()) {
        r = NX_ERROR_BUSY;
        goto done;
    }
    p->timer = true;
    if (!acquire_pads(p))
        goto done;
    p->idle = (c->idle_high ? MAINS_IDLE : 0U) |
              (c->idle_complement_high ? COMPLEMENTS_IDLE : 0U) |
              MASTER_TRIGGER;
    p->protection = code | TIMER_CCHP_IOS | TIMER_CCHP_ROS | TIMER_CCHP_BRKEN |
                    (c->active_high ? TIMER_CCHP_BRKP : 0U);
    TIMER_CTL1(TIMER0) = p->idle;
    timer_prescaler_config(TIMER0, (uint16_t)(TIMER_HZ / c->tick_hz - 1U),
                           TIMER_PSC_RELOAD_UPDATE);
    timer_autoreload_value_config(TIMER0, c->period_ticks - 1U);
    TIMER_CHCTL0(TIMER0) = CHANNEL_MODE0;
    TIMER_CHCTL1(TIMER0) = CHANNEL_MODE1;
    TIMER_CCHP(TIMER0) = p->protection;
    timer_auto_reload_shadow_enable(TIMER0);
    timer_event_software_generate(TIMER0, TIMER_EVENT_SRC_UPG);
    NX_GD_PAIR_ACK(TIMER_INTF_UPIF);
    p->old_priority = (uint8_t)NVIC_GetPriority(PAIR_IRQ);
    p->vector = true;
    NVIC_SetPriority(PAIR_IRQ, c->priority);
    NVIC_EnableIRQ(PAIR_IRQ);
    timer_interrupt_enable(TIMER0, TIMER_INT_BRK);
    nx_arch_dsb();
    p->ready = true;
    if (!base(p) || !pads_at(p, false) || !NVIC_GetEnableIRQ(PAIR_IRQ) ||
        NVIC_GetPriority(PAIR_IRQ) != c->priority ||
        TIMER_DMAINTEN(TIMER0) != TIMER_DMAINTEN_BRKIE ||
        TIMER_CHCTL2(TIMER0) != 0U || (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) ||
        (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN)) {
        p->ready = false;
        goto done;
    }
    observe(p);
    r = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return r;
}
static nx_result_t set_duty(void* ctx, uint32_t duty) {
    nx_gd_pair_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->ready)
        return NX_ERROR_STATE;
    if (duty > p->config->period_ticks)
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_STATE;
    if (base(p)) {
        timer_channel_output_pulse_value_config(TIMER0, TIMER_CH_0, duty);
        nx_arch_dsb();
        if (TIMER_CH0CV(TIMER0) == duty) {
            p->duty = duty;
            r = NX_SUCCESS;
        } else
            r = NX_ERROR_IO;
    }
    nx_arch_irq_restore(mask);
    return r;
}
/* Park both outputs before relinquishing counter, channel and interrupt leases.
 */
static nx_result_t isolate(nx_gd_pair_t* p) {
    if (!live() || !bank())
        return NX_ERROR_IO;
    timer_primary_output_config(TIMER0, DISABLE);
    nx_arch_dsb();
    if (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN)
        return NX_ERROR_IO;
    TIMER_CHCTL2(TIMER0) &= ~(uint32_t)PAIR_CHANNELS;
    timer_disable(TIMER0);
    if (p->pads && !known_mux(p))
        return NX_ERROR_BUSY;
    if (p->pads)
        gpio_mode_set(PAIR_GPIO, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, OUTPUTS);
    nx_arch_dsb();
    return !(TIMER_CHCTL2(TIMER0) & PAIR_CHANNELS) &&
                   !(TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) &&
                   (!p->pads ||
                    ((GPIO_CTL(PAIR_GPIO) & OUTPUT_MODES) ==
                         (pad_modes(false) & OUTPUT_MODES) &&
                     (GPIO_OCTL(PAIR_GPIO) & OUTPUTS) == latch(p->config)))
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
static nx_result_t start(void* ctx) {
    nx_gd_pair_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->ready)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_STATE;
    if (!base(p))
        goto done;
    observe(p);
    if (p->fault)
        goto done;
    r = NX_ERROR_BUSY;
    if (!pads_at(p, false) || TIMER_CHCTL2(TIMER0) ||
        (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) ||
        (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN) ||
        TIMER_DMAINTEN(TIMER0) != TIMER_DMAINTEN_BRKIE)
        goto done;
    timer_event_software_generate(TIMER0, TIMER_EVENT_SRC_UPG);
    TIMER_CHCTL2(TIMER0) |= PAIR_CHANNELS;
    timer_enable(TIMER0);
    nx_arch_dsb();
    observe(p);
    if (!p->fault) {
        timer_primary_output_config(TIMER0, ENABLE);
        nx_arch_dsb();
        observe(p);
    }
    if (!p->fault && (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN) &&
        TIMER_CHCTL2(TIMER0) == PAIR_CHANNELS &&
        (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN)) {
        gpio_mode_set(PAIR_GPIO, GPIO_MODE_AF, GPIO_PUPD_NONE, OUTPUTS);
        nx_arch_dsb();
        observe(p);
        if (!p->fault && pads_at(p, true)) {
            r = NX_SUCCESS;
            goto done;
        }
    }
    p->fault = true;
    (void)isolate(p);
    r = NX_ERROR_IO;
done:
    nx_arch_irq_restore(mask);
    return r;
}
static nx_result_t stop(void* ctx) {
    nx_gd_pair_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->ready)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = isolate(p);
    if (r == NX_SUCCESS)
        observe(p);
    nx_arch_irq_restore(mask);
    return r;
}
static nx_result_t clear(void* ctx) {
    nx_gd_pair_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->ready)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_BUSY;
    if (!base(p) || !pads_at(p, false) || !NVIC_GetEnableIRQ(PAIR_IRQ) ||
        NVIC_GetActive(PAIR_IRQ) || input(p) ||
        (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN) || TIMER_CHCTL2(TIMER0) ||
        (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN))
        goto done;
    NX_GD_PAIR_ACK(TIMER_INTF_BRKIF);
    NVIC_ClearPendingIRQ(PAIR_IRQ);
    timer_interrupt_enable(TIMER0, TIMER_INT_BRK);
    nx_arch_dsb();
    p->fault = false;
    observe(p);
    if (p->fault || NVIC_GetPendingIRQ(PAIR_IRQ) ||
        !(TIMER_DMAINTEN(TIMER0) & TIMER_DMAINTEN_BRKIE)) {
        p->fault = true;
        r = NX_ERROR_IO;
    } else
        r = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return r;
}
static nx_result_t state(const void* ctx, nx_advanced_pwm_state_t* out) {
    const nx_gd_pair_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p ||
        !nx_io_dispatch_span(out, sizeof(*out),
                             _Alignof(nx_advanced_pwm_state_t)) ||
        nx_io_dispatch_overlap(out, sizeof(*out), p, sizeof(*p)) ||
        (p->config && nx_io_dispatch_overlap(out, sizeof(*out), p->config,
                                             sizeof(*p->config))) ||
        nx_io_dispatch_overlap(out, sizeof(*out),
                               (const void*)(uintptr_t)TIMER0, 0x60U) ||
        nx_io_dispatch_overlap(out, sizeof(*out),
                               (const void*)(uintptr_t)PAIR_GPIO, 0x40U) ||
        nx_io_dispatch_overlap(out, sizeof(*out), (const void*)(uintptr_t)RCU,
                               0x100U))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_STATE;
    if (base(p)) {
        bool fault =
            p->fault || input(p) || (TIMER_INTF(TIMER0) & TIMER_INTF_BRKIF);
        bool run = (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN) &&
                   TIMER_CHCTL2(TIMER0) == PAIR_CHANNELS &&
                   (TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) && pads_at(p, true);
        *out = (nx_advanced_pwm_state_t){p->config->period_ticks,
                                         p->duty,
                                         p->config->tick_hz,
                                         p->config->deadtime_ticks,
                                         TIMER_HZ,
                                         run,
                                         fault};
        r = NX_SUCCESS;
    }
    nx_arch_irq_restore(mask);
    return r;
}
nx_result_t nx_gd_pair_close(nx_gd_pair_t* p) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p)
        return NX_ERROR_INVALID;
    if (!p->config)
        return NX_SUCCESS;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_IO;
    if (p->timer && !p->resetting) {
        if ((RCU_APB2RST & RCU_APB2RST_TIMER0RST) || !live())
            goto done;
        if (isolate(p) != NX_SUCCESS)
            goto done;
        timer_interrupt_disable(TIMER0, TIMER_INT_BRK);
        nx_arch_dsb();
        if (TIMER_DMAINTEN(TIMER0) & TIMER_DMAINTEN_BRKIE)
            goto done;
    }
    p->ready = false;
    if (p->vector) {
        if (peer_irq() || NVIC_GetActive(PAIR_IRQ)) {
            r = NX_ERROR_BUSY;
            goto done;
        }
        NVIC_DisableIRQ(PAIR_IRQ);
        NVIC_ClearPendingIRQ(PAIR_IRQ);
        NVIC_SetPriority(PAIR_IRQ, p->old_priority);
        nx_arch_dsb();
        if (NVIC_GetEnableIRQ(PAIR_IRQ) || NVIC_GetPendingIRQ(PAIR_IRQ) ||
            NVIC_GetPriority(PAIR_IRQ) != p->old_priority)
            goto done;
        p->vector = false;
    }
    if (p->pads) {
        if (!restore_pads(p))
            goto done;
        p->pads = false;
    }
    if (p->timer) {
        if (!p->resetting) {
            rcu_periph_reset_enable(RCU_TIMER0RST);
            nx_arch_dsb();
            if (!(RCU_APB2RST & RCU_APB2RST_TIMER0RST))
                goto done;
            p->resetting = true;
        }
        rcu_periph_reset_disable(RCU_TIMER0RST);
        nx_arch_dsb();
        if ((RCU_APB2RST & RCU_APB2RST_TIMER0RST) || !cold())
            goto done;
        p->resetting = false;
        p->timer = false;
    }
    if (p->gate && !gate(false))
        goto done;
    *p = (nx_gd_pair_t){0};
    r = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return r;
}
const nx_advanced_pwm_ops_t nx_gd_pair_ops = {set_duty, start, stop, state,
                                              clear};

#if defined(NX_GD32_TIMER0_GROUP)
/* The selected group specializes the same cold break, pin and vector owner. */
bool nx_gd_group_core_ready(nx_gd_pair_t* p) {
    if (!base(p))
        return false;
    observe(p);
    const bool active = (TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN) != 0U;
    return !p->fault && pads_at(p, active) &&
           TIMER_CHCTL2(TIMER0) == (active ? PAIR_CHANNELS : 0U) &&
           ((TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) != 0U) == active;
}
bool nx_gd_group_core_fault(nx_gd_pair_t* p) {
    if (!live() || !bank())
        return true;
    observe(p);
    return p->fault;
}
void nx_gd_group_core_isolate(nx_gd_pair_t* p) {
    p->fault = true;
    (void)isolate(p);
}
#endif
