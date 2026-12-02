/**
 * \file group.c
 * \brief Coherent three-phase TIMER0 preload publication and latched failure.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "group.h"
#include "dispatch_checks.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#ifndef NX_GD_GROUP_WRITE
#define NX_GD_GROUP_WRITE(reg, value) ((reg) = (value))
#endif
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool outside(const nx_gd_group_t* p, const void* addr, size_t bytes,
                    size_t alignment) {
    return nx_io_dispatch_span(addr, bytes, alignment) &&
           !nx_io_dispatch_overlap(addr, bytes, p, sizeof(*p)) &&
           (!p->pair.config ||
            !nx_io_dispatch_overlap(addr, bytes, p->pair.config,
                                    sizeof(*p->pair.config))) &&
           !nx_io_dispatch_overlap(addr, bytes, (const void*)(uintptr_t)TIMER0,
                                   0x60U) &&
           !nx_io_dispatch_overlap(addr, bytes, (const void*)(uintptr_t)GPIOE,
                                   0x30U) &&
           !nx_io_dispatch_overlap(addr, bytes, (const void*)(uintptr_t)RCU,
                                   0x100U);
}
static bool stored(const nx_gd_group_t* p) {
    return TIMER_CH0CV(TIMER0) == p->pair.duty &&
           TIMER_CH1CV(TIMER0) == p->compare[0] &&
           TIMER_CH2CV(TIMER0) == p->compare[1] &&
           TIMER_CH3CV(TIMER0) == p->compare[2];
}
static nx_result_t quarantine(nx_gd_group_t* p) {
    p->quarantined = true;
    p->staged = false;
    nx_gd_group_core_isolate(&p->pair);
    return NX_ERROR_IO;
}
nx_result_t nx_gd_group_prepare(nx_gd_group_t* p,
                                const nx_gd_pair_config_t* cfg) {
    if (!p)
        return NX_ERROR_INVALID;
    return nx_gd_pair_prepare(&p->pair, cfg);
}
static nx_result_t commit(void* ctx, const nx_pwm_group_frame_t* frame) {
    nx_gd_group_t* p = ctx;
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (!p || !p->pair.ready)
        return NX_ERROR_STATE;
    if (!outside(p, frame, sizeof(*frame), _Alignof(nx_pwm_group_frame_t)) ||
        frame->channel_count != 3U ||
        !outside(p, frame->duty_ticks, 3U * sizeof(uint32_t),
                 _Alignof(uint32_t)) ||
        !frame->trigger_ticks ||
        frame->trigger_ticks >= p->pair.config->period_ticks)
        return NX_ERROR_INVALID;
    const uint32_t a = frame->duty_ticks[0], b = frame->duty_ticks[1],
                   c = frame->duty_ticks[2], trigger = frame->trigger_ticks;
    if (a > p->pair.config->period_ticks || b > p->pair.config->period_ticks ||
        c > p->pair.config->period_ticks)
        return NX_ERROR_INVALID;
    const nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_STATE;
    if (p->quarantined)
        goto done;
    if (!nx_gd_group_core_ready(&p->pair)) {
        if (p->pair.fault)
            p->staged = false;
        else
            r = quarantine(p);
        goto done;
    }
    if (!stored(p)) {
        r = quarantine(p);
        goto done;
    }
    /* An update can publish the preceding complete frame before this write.
     * Once UPDIS reads high no counter rollover transfers a partial set. */
    NX_GD_GROUP_WRITE(TIMER_CTL0(TIMER0),
                      TIMER_CTL0(TIMER0) | TIMER_CTL0_UPDIS);
    nx_arch_dsb();
    if (!(TIMER_CTL0(TIMER0) & TIMER_CTL0_UPDIS)) {
        r = quarantine(p);
        goto done;
    }
    NX_GD_GROUP_WRITE(TIMER_CH0CV(TIMER0), a);
    NX_GD_GROUP_WRITE(TIMER_CH1CV(TIMER0), b);
    NX_GD_GROUP_WRITE(TIMER_CH2CV(TIMER0), c);
    NX_GD_GROUP_WRITE(TIMER_CH3CV(TIMER0), trigger);
    nx_arch_dsb();
    if (TIMER_CH0CV(TIMER0) != a || TIMER_CH1CV(TIMER0) != b ||
        TIMER_CH2CV(TIMER0) != c || TIMER_CH3CV(TIMER0) != trigger ||
        nx_gd_group_core_fault(&p->pair)) {
        r = quarantine(p);
        goto done;
    }
    NX_GD_GROUP_WRITE(TIMER_CTL0(TIMER0),
                      TIMER_CTL0(TIMER0) & ~TIMER_CTL0_UPDIS);
    nx_arch_dsb();
    if (TIMER_CTL0(TIMER0) & TIMER_CTL0_UPDIS) {
        r = quarantine(p);
        goto done;
    }
    p->pair.duty = a;
    p->compare[0] = b;
    p->compare[1] = c;
    p->compare[2] = trigger;
    p->staged = true;
    r = NX_SUCCESS;
done:
    nx_arch_irq_restore(mask);
    return r;
}
static nx_result_t start(void* ctx) {
    nx_gd_group_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->pair.ready || p->quarantined || !p->staged)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t r = NX_ERROR_STATE;
    if (nx_gd_group_core_ready(&p->pair))
        r = stored(p) ? NX_SUCCESS : quarantine(p);
    else if (!p->pair.fault)
        r = quarantine(p);
    nx_arch_irq_restore(mask);
    return r == NX_SUCCESS ? nx_gd_pair_ops.start(&p->pair) : r;
}
static nx_result_t stop(void* ctx) {
    nx_gd_group_t* p = ctx;
    if (!p)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_gd_pair_ops.stop(&p->pair);
    if (p->pair.fault)
        p->staged = false;
    return r;
}
static nx_result_t clear(void* ctx) {
    nx_gd_group_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->pair.ready || p->quarantined)
        return NX_ERROR_STATE;
    if (p->pair.fault || nx_gd_group_core_fault(&p->pair))
        p->staged = false;
    return nx_gd_pair_ops.clear_fault(&p->pair);
}
static nx_result_t state(const void* ctx, nx_pwm_group_state_t* out) {
    const nx_gd_group_t* p = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->pair.ready)
        return NX_ERROR_STATE;
    if (!outside(p, out, sizeof(*out), _Alignof(nx_pwm_group_state_t)))
        return NX_ERROR_INVALID;
    nx_advanced_pwm_state_t pair = {0};
    nx_result_t r = nx_gd_pair_ops.state(&p->pair, &pair);
    if (r != NX_SUCCESS && !p->quarantined)
        return r;
    const nx_gd_pair_config_t* cfg = p->pair.config;
    const bool powered = (RCU_APB2EN & RCU_APB2EN_TIMER0EN) &&
                         !(RCU_APB2RST & RCU_APB2RST_TIMER0RST);
    if (!powered)
        return NX_ERROR_STATE;
    *out = (nx_pwm_group_state_t){
        .period_ticks = cfg->period_ticks,
        .tick_hz = cfg->tick_hz,
        .deadtime_ticks = cfg->deadtime_ticks,
        .deadtime_hz = 16000000U,
        .channel_count = 3,
        .running = p->quarantined ? ((TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN) &&
                                     (TIMER_CHCTL2(TIMER0) & UINT32_C(0x555)))
                                  : pair.running,
        .fault = p->quarantined || pair.fault,
        .quarantined = p->quarantined};
    return NX_SUCCESS;
}
void nx_gd_group_irq(nx_gd_group_t* p) {
    if (!p)
        return;
    nx_gd_pair_irq(&p->pair);
    if (p->pair.fault)
        p->staged = false;
}
nx_result_t nx_gd_group_close(nx_gd_group_t* p) {
    if (!p)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_gd_pair_close(&p->pair);
    if (r == NX_SUCCESS)
        *p = (nx_gd_group_t){0};
    return r;
}
const nx_pwm_group_ops_t nx_gd_group_ops = {commit, start, stop, clear, state};
