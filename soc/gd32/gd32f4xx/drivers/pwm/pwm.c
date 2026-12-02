/**
 * \file            pwm.c
 * \brief           Edge-aligned GD32 TIMER2_CH0 with a separately parked pad
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/pwm/pwm.h"
#include "dispatch_checks.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"

#ifndef NX_GD_PWM_IRQ_BUSY
#define NX_GD_PWM_IRQ_BUSY()                                                   \
    (NVIC_GetEnableIRQ(TIMER2_IRQn) || NVIC_GetPendingIRQ(TIMER2_IRQn) ||      \
     NVIC_GetActive(TIMER2_IRQn))
#endif
#ifndef NX_GD_PWM_WRITE
#define NX_GD_PWM_WRITE(reg, v) ((reg) = (v))
#endif
enum {
    PAD_MODE_SHIFT = 12,
    AF_SHIFT = 24,
    PWM0 = 6U << 4,
    PAD_MODE_MASK = 3U << 12
};
static const nx_gd32_gpio_config_t pad_config = {
    .registers = GPIOA,
    .mask = GPIO_PIN_6,
    .initial = 0U,
    .output_type = GPIO_OTYPE_PP,
};
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool timer_live(void) {
    return (RCU_APB1EN & RCU_APB1EN_TIMER2EN) &&
           !(RCU_APB1RST & RCU_APB1RST_TIMER2RST);
}
static bool pad_available(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_PAEN) &&
           !(RCU_AHB1RST & RCU_AHB1RST_PARST) &&
           !((GPIO_LOCK(GPIOA) & GPIO_LOCK_LKK) &&
             (GPIO_LOCK(GPIOA) & GPIO_PIN_6));
}
static bool set_gate(bool enable) {
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    uint32_t gate = RCU_APB1EN;
    NX_GD_PWM_WRITE(RCU_APB1EN, enable ? gate | RCU_APB1EN_TIMER2EN
                                       : gate & ~(uint32_t)RCU_APB1EN_TIMER2EN);
    nx_arch_dsb();
    bool proven = ((RCU_APB1EN & RCU_APB1EN_TIMER2EN) != 0U) == enable;
    nx_arch_irq_restore(mask);
    return proven;
}
static bool idle_timer(void) {
    return TIMER_CTL0(TIMER2) == 0U && TIMER_CTL1(TIMER2) == 0U &&
           TIMER_SMCFG(TIMER2) == 0U && TIMER_DMAINTEN(TIMER2) == 0U &&
           TIMER_INTF(TIMER2) == 0U && TIMER_CHCTL0(TIMER2) == 0U &&
           TIMER_CHCTL1(TIMER2) == 0U && TIMER_CHCTL2(TIMER2) == 0U &&
           TIMER_PSC(TIMER2) == 0U && TIMER_CAR(TIMER2) == 0U &&
           TIMER_CH0CV(TIMER2) == 0U && TIMER_CNT(TIMER2) == 0U;
}
static bool parked(void) {
    return (GPIO_CTL(GPIOA) & PAD_MODE_MASK) == (1U << PAD_MODE_SHIFT) &&
           (GPIO_OCTL(GPIOA) & GPIO_PIN_6) == 0U &&
           (GPIO_OMODE(GPIOA) & GPIO_PIN_6) == 0U;
}
/** \brief Recheck the live pad route and timer gates before reporting state. */
static bool output_matches(bool running) {
    if (!running)
        return parked() && TIMER_CTL0(TIMER2) == TIMER_CTL0_ARSE &&
               TIMER_CHCTL2(TIMER2) == 0U;
    return TIMER_CTL0(TIMER2) == (TIMER_CTL0_ARSE | TIMER_CTL0_CEN) &&
           TIMER_CHCTL2(TIMER2) == TIMER_CHCTL2_CH0EN &&
           (GPIO_CTL(GPIOA) & PAD_MODE_MASK) == (2U << PAD_MODE_SHIFT) &&
           (GPIO_AFSEL0(GPIOA) & GPIO_AFSEL0_SEL6) == (2U << AF_SHIFT);
}

static bool base_ready(const nx_gd_pwm_t* p) {
    return p->prepared && nx_gd32_system_ready() && timer_live() &&
           pad_available() && TIMER_PSC(TIMER2) == 15U &&
           TIMER_CAR(TIMER2) == p->state.period_ticks - 1U &&
           TIMER_CHCTL0(TIMER2) == (PWM0 | TIMER_CHCTL0_CH0COMSEN) &&
           TIMER_SMCFG(TIMER2) == 0U && TIMER_DMAINTEN(TIMER2) == 0U &&
           TIMER_CH0CV(TIMER2) == p->state.duty_ticks &&
           output_matches(p->state.running);
}
/** \brief Park the output at verified low before withdrawing either timer
 * enable. */
static nx_result_t park(nx_gd_pwm_t* p) {
    if (!pad_available() || !timer_live())
        return NX_ERROR_IO;
    GPIO_BOP(GPIOA) = GPIO_PIN_6 << 16U;
    gpio_mode_set(GPIOA, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, GPIO_PIN_6);
    nx_arch_dsb();
    if (!parked())
        return NX_ERROR_IO;
    NX_GD_PWM_WRITE(TIMER_CHCTL2(TIMER2), 0U);
    NX_GD_PWM_WRITE(TIMER_CTL0(TIMER2), TIMER_CTL0_ARSE);
    nx_arch_dsb();
    if (TIMER_CHCTL2(TIMER2) != 0U || TIMER_CTL0(TIMER2) != TIMER_CTL0_ARSE)
        return NX_ERROR_IO;
    p->state.running = false;
    return NX_SUCCESS;
}
nx_result_t nx_gd_pwm_prepare(nx_gd_pwm_t* p, const nx_gd_pwm_config_t* cfg) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !cfg || cfg->registers != TIMER2 || cfg->gpio != GPIOA ||
        cfg->channel != 0U || cfg->pin != 6U || cfg->inactive_latch != 0U ||
        cfg->clock_hz != 16000000U || cfg->tick_hz != 1000000U ||
        cfg->period_ticks < 2U || cfg->period_ticks > UINT16_MAX ||
        cfg->duty_ticks > cfg->period_ticks)
        return NX_ERROR_INVALID;
    if (p->gate || p->pad.config)
        return NX_ERROR_BUSY;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    if (!pad_available() || NX_GD_PWM_IRQ_BUSY() ||
        (RCU_APB1EN & RCU_APB1EN_TIMER2EN) ||
        (RCU_APB1RST & RCU_APB1RST_TIMER2RST))
        return NX_ERROR_BUSY;
    uint32_t mode = GPIO_CTL(GPIOA) & PAD_MODE_MASK;
    if (mode != 0U && !(mode == (1U << PAD_MODE_SHIFT) && parked()))
        return NX_ERROR_BUSY;
    p->gate = true;
    if (!set_gate(true))
        return NX_ERROR_IO;
    if (!idle_timer()) {
        if (!set_gate(false))
            return NX_ERROR_IO;
        p->gate = false;
        return NX_ERROR_BUSY;
    }
    p->saved_af = GPIO_AFSEL0(GPIOA) & GPIO_AFSEL0_SEL6;
    nx_result_t result = nx_gd32_gpio_prepare(&p->pad, &pad_config);
    if (result != NX_SUCCESS)
        return result;
    p->state = (nx_pwm_state_t){cfg->period_ticks, cfg->duty_ticks,
                                cfg->tick_hz, false};
    p->programmed = true;
    NX_GD_PWM_WRITE(TIMER_PSC(TIMER2), 15U);
    NX_GD_PWM_WRITE(TIMER_CAR(TIMER2), cfg->period_ticks - 1U);
    NX_GD_PWM_WRITE(TIMER_CH0CV(TIMER2), cfg->duty_ticks);
    NX_GD_PWM_WRITE(TIMER_CHCTL0(TIMER2), PWM0 | TIMER_CHCTL0_CH0COMSEN);
    NX_GD_PWM_WRITE(TIMER_CTL0(TIMER2), TIMER_CTL0_ARSE);
    NX_GD_PWM_WRITE(TIMER_SWEVG(TIMER2), TIMER_SWEVG_UPG);
    NX_GD_PWM_WRITE(TIMER_INTF(TIMER2), 0U);
    nx_arch_dsb();
    p->prepared = true;
    if (!base_ready(p) || !parked() || TIMER_CH0CV(TIMER2) != cfg->duty_ticks ||
        TIMER_CHCTL2(TIMER2) != 0U || TIMER_CTL0(TIMER2) != TIMER_CTL0_ARSE) {
        p->prepared = false;
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}
static nx_result_t set(void* context, uint32_t period, uint32_t duty) {
    nx_gd_pwm_t* p = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || period < 2U || period > UINT16_MAX || duty > period)
        return NX_ERROR_INVALID;
    if (!base_ready(p) || period != p->state.period_ticks)
        return NX_ERROR_STATE;
    NX_GD_PWM_WRITE(TIMER_CH0CV(TIMER2), duty);
    nx_arch_dsb();
    if (TIMER_CH0CV(TIMER2) != duty)
        return NX_ERROR_IO;
    p->state.duty_ticks = duty;
    return NX_SUCCESS;
}
static nx_result_t start(void* context) {
    nx_gd_pwm_t* p = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p)
        return NX_ERROR_INVALID;
    if (!base_ready(p))
        return NX_ERROR_STATE;
    if (p->state.running)
        return NX_SUCCESS;
    if (!parked() || TIMER_CHCTL2(TIMER2) != 0U ||
        TIMER_CTL0(TIMER2) != TIMER_CTL0_ARSE)
        return NX_ERROR_BUSY;
    /* Prime the active compare while isolated, including exact 0% and 100%.
     * Live updates then use the shadow and follow the documented rising edge.
     */
    NX_GD_PWM_WRITE(TIMER_CHCTL0(TIMER2), PWM0);
    NX_GD_PWM_WRITE(TIMER_CH0CV(TIMER2), p->state.duty_ticks);
    NX_GD_PWM_WRITE(TIMER_CHCTL0(TIMER2), PWM0 | TIMER_CHCTL0_CH0COMSEN);
    NX_GD_PWM_WRITE(TIMER_SWEVG(TIMER2), TIMER_SWEVG_UPG);
    NX_GD_PWM_WRITE(TIMER_INTF(TIMER2), 0U);
    gpio_af_set(GPIOA, GPIO_AF_2, GPIO_PIN_6);
    if ((GPIO_AFSEL0(GPIOA) & GPIO_AFSEL0_SEL6) != (2U << AF_SHIFT) ||
        TIMER_CH0CV(TIMER2) != p->state.duty_ticks)
        return NX_ERROR_IO;
    NX_GD_PWM_WRITE(TIMER_CHCTL2(TIMER2), TIMER_CHCTL2_CH0EN);
    NX_GD_PWM_WRITE(TIMER_CTL0(TIMER2), TIMER_CTL0_ARSE | TIMER_CTL0_CEN);
    nx_arch_dsb();
    if (TIMER_CTL0(TIMER2) != (TIMER_CTL0_ARSE | TIMER_CTL0_CEN) ||
        TIMER_CHCTL2(TIMER2) != TIMER_CHCTL2_CH0EN) {
        (void)park(p);
        return NX_ERROR_IO;
    }
    gpio_mode_set(GPIOA, GPIO_MODE_AF, GPIO_PUPD_NONE, GPIO_PIN_6);
    nx_arch_dsb();
    if ((GPIO_CTL(GPIOA) & PAD_MODE_MASK) != (2U << PAD_MODE_SHIFT)) {
        (void)park(p);
        return NX_ERROR_IO;
    }
    p->state.running = true;
    return NX_SUCCESS;
}
static nx_result_t stop(void* context) {
    nx_gd_pwm_t* p = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->prepared)
        return NX_ERROR_INVALID;
    return park(p);
}
static nx_result_t state(const void* context, nx_pwm_state_t* out) {
    const nx_gd_pwm_t* p = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p ||
        !nx_io_dispatch_span(out, sizeof(*out), _Alignof(nx_pwm_state_t)) ||
        nx_io_dispatch_overlap(p, sizeof(*p), out, sizeof(*out)) ||
        nx_io_dispatch_overlap((const void*)(uintptr_t)&TIMER_CTL0(TIMER2),
                               0x54U, out, sizeof(*out)) ||
        nx_io_dispatch_overlap((const void*)(uintptr_t)&GPIO_CTL(GPIOA), 0x2cU,
                               out, sizeof(*out)) ||
        nx_io_dispatch_overlap((const void*)(uintptr_t)&RCU_CTL, 0x100U, out,
                               sizeof(*out)))
        return NX_ERROR_INVALID;
    if (!base_ready(p))
        return NX_ERROR_STATE;
    *out = p->state;
    return NX_SUCCESS;
}
nx_result_t nx_gd_pwm_close(nx_gd_pwm_t* p) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p)
        return NX_ERROR_INVALID;
    if (p->programmed) {
        nx_result_t status = park(p);
        if (status != NX_SUCCESS)
            return status;
        NX_GD_PWM_WRITE(TIMER_CTL0(TIMER2), 0U);
        NX_GD_PWM_WRITE(TIMER_CHCTL0(TIMER2), 0U);
        NX_GD_PWM_WRITE(TIMER_PSC(TIMER2), 0U);
        NX_GD_PWM_WRITE(TIMER_CAR(TIMER2), 0U);
        NX_GD_PWM_WRITE(TIMER_CH0CV(TIMER2), 0U);
        NX_GD_PWM_WRITE(TIMER_SWEVG(TIMER2), TIMER_SWEVG_UPG);
        NX_GD_PWM_WRITE(TIMER_CNT(TIMER2), 0U);
        NX_GD_PWM_WRITE(TIMER_INTF(TIMER2), 0U);
        nx_arch_dsb();
        if (!idle_timer())
            return NX_ERROR_IO;
        gpio_af_set(GPIOA, p->saved_af >> AF_SHIFT, GPIO_PIN_6);
        if ((GPIO_AFSEL0(GPIOA) & GPIO_AFSEL0_SEL6) != p->saved_af)
            return NX_ERROR_IO;
        p->programmed = false;
        p->prepared = false;
    }
    if (p->pad.config) {
        if (!pad_available())
            return NX_ERROR_IO;
        nx_result_t restored = nx_gd32_gpio_close(&p->pad);
        if (restored != NX_SUCCESS)
            return restored;
    }
    if (p->gate && !set_gate(false))
        return NX_ERROR_IO;
    p->gate = false;
    return NX_SUCCESS;
}
const nx_pwm_ops_t nx_gd_pwm_ops = {
    .set = set, .start = start, .stop = stop, .state = state};
