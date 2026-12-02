/**
 * \file            iref.c
 * \brief           GD32 current reference driver for PB0
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "iref.h"
#include "dispatch_checks.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_iref.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool available(void) {
    return nx_gd32_system_ready() && (RCU_ADDAPB1EN & RCU_ADDAPB1EN_IREFEN) &&
           (RCU_AHB1EN & RCU_AHB1EN_PBEN) &&
           (GPIO_CTL(GPIOB) & 3U) == GPIO_MODE_ANALOG &&
           (GPIO_PUD(GPIOB) & 3U) == 0U;
}
/* All mode, polarity and code changes take place with verified CREN=0. */
static bool disable(void) {
    if (!(RCU_ADDAPB1EN & RCU_ADDAPB1EN_IREFEN))
        return false;
    iref_disable();
    nx_arch_dsb();
    return (IREF_CTL & IREF_CTL_CREN) == 0U;
}
nx_result_t nx_gd_iref_close(nx_gd_iref_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    s->open = false;
    if (s->control) {
        if (!disable())
            return NX_ERROR_IO;
        if ((IREF_CTL & IREF_CTL_CPT) != IREF_CUR_PRECISION_TRIM_15)
            iref_precision_trim_value_set(IREF_CUR_PRECISION_TRIM_15);
        iref_step_data_config(IREF_CUR_STEP_DATA_0);
        iref_sink_set(IREF_SOURCE_CURRENT);
        iref_mode_set(IREF_MODE_LOW_POWER);
        if (IREF_CTL != IREF_CUR_PRECISION_TRIM_15)
            return NX_ERROR_IO;
        s->control = false;
    }
    if (s->pad) {
        if (!(RCU_AHB1EN & RCU_AHB1EN_PBEN))
            return NX_ERROR_IO;
        gpio_mode_set(GPIOB, s->previous_mode, s->previous_pull, GPIO_PIN_0);
        if ((GPIO_CTL(GPIOB) & 3U) != s->previous_mode ||
            (GPIO_PUD(GPIOB) & 3U) != s->previous_pull)
            return NX_ERROR_IO;
        s->pad = false;
    }
    if (s->gpio_gate) {
        rcu_periph_clock_disable(RCU_GPIOB);
        if (RCU_AHB1EN & RCU_AHB1EN_PBEN)
            return NX_ERROR_IO;
        s->gpio_gate = false;
    }
    if (s->iref_gate) {
        rcu_periph_clock_disable(RCU_IREF);
        if (RCU_ADDAPB1EN & RCU_ADDAPB1EN_IREFEN)
            return NX_ERROR_IO;
        s->iref_gate = false;
    }
    s->fault = false;
    return NX_SUCCESS;
}
static nx_result_t prepare(nx_gd_iref_t* s, uint32_t range) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->open || s->iref_gate || s->gpio_gate || s->pad || s->control ||
        s->fault)
        return NX_ERROR_BUSY;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    if (RCU_ADDAPB1EN & RCU_ADDAPB1EN_IREFEN)
        return NX_ERROR_BUSY;
    nx_result_t result = NX_ERROR_IO;
    s->iref_gate = true;
    rcu_periph_clock_enable(RCU_IREF);
    nx_arch_dsb();
    if (!(RCU_ADDAPB1EN & RCU_ADDAPB1EN_IREFEN))
        goto failed;
    /* Refuse a live output or a non-default trim retained by another owner. */
    if (IREF_CTL != IREF_CUR_PRECISION_TRIM_15) {
        result = NX_ERROR_BUSY;
        goto failed;
    }
    if (!(RCU_AHB1EN & RCU_AHB1EN_PBEN)) {
        s->gpio_gate = true;
        rcu_periph_clock_enable(RCU_GPIOB);
        nx_arch_dsb();
    }
    if (!(RCU_AHB1EN & RCU_AHB1EN_PBEN))
        goto failed;
    if (GPIO_LOCK(GPIOB) & GPIO_LOCK_LK0) {
        result = NX_ERROR_BUSY;
        goto failed;
    }
    s->previous_mode = GPIO_CTL(GPIOB) & 3U;
    s->previous_pull = GPIO_PUD(GPIOB) & 3U;
    s->pad = true;
    gpio_mode_set(GPIOB, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, GPIO_PIN_0);
    if (!available())
        goto failed;
    s->control = true;
    iref_mode_set(range);
    s->expected = IREF_CUR_PRECISION_TRIM_15 | range;
    if (IREF_CTL != s->expected)
        goto failed;
    s->open = true;
    return NX_SUCCESS;
failed:
    return nx_gd_iref_close(s) == NX_SUCCESS ? result : NX_ERROR_IO;
}
nx_result_t nx_gd_iref_prepare_low(nx_gd_iref_t* s) {
    return prepare(s, IREF_MODE_LOW_POWER);
}
nx_result_t nx_gd_iref_prepare_high(nx_gd_iref_t* s) {
    return prepare(s, IREF_MODE_HIGH_CURRENT);
}
nx_result_t nx_gd_iref_ready(const nx_gd_iref_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->fault)
        return NX_ERROR_BUSY;
    if (!s->open)
        return NX_ERROR_STATE;
    if (!available() || IREF_CTL != s->expected)
        return NX_ERROR_IO;
    return NX_SUCCESS;
}
nx_result_t nx_gd_iref_fault(nx_gd_iref_t* s) {
    s->fault = true;
    (void)disable();
    return NX_ERROR_IO;
}
static nx_result_t set(void* ctx, int32_t ua) {
    nx_gd_iref_t* s = ctx;
    nx_result_t rc = nx_gd_iref_ready(s);
    if (rc == NX_ERROR_IO)
        return nx_gd_iref_fault(s);
    if (rc != NX_SUCCESS)
        return rc;
    const uint32_t range = s->expected & IREF_CTL_SSEL;
    const int32_t step = range ? 8 : 1;
    const int32_t limit = 63 * step;
    if (ua < -limit || ua > limit || ua % step)
        return NX_ERROR_INVALID;
    const uint32_t magnitude = (uint32_t)(ua < 0 ? -ua : ua);
    const uint32_t polarity = ua < 0 ? IREF_SINK_CURRENT : IREF_SOURCE_CURRENT;
    const uint32_t code = CTL_CSDT(magnitude / (uint32_t)step);
    const uint32_t fields =
        (s->expected & IREF_CTL_CPT) | range | polarity | code;
    const uint32_t target = fields | (ua ? IREF_CTL_CREN : 0U);
    if (target == s->expected)
        return NX_SUCCESS;
    if (!disable())
        return nx_gd_iref_fault(s);
    iref_sink_set(polarity);
    iref_step_data_config(code);
    if (IREF_CTL != fields)
        return nx_gd_iref_fault(s);
    if (ua) {
        iref_enable();
        nx_arch_dsb();
        if (IREF_CTL != target)
            return nx_gd_iref_fault(s);
    }
    s->expected = target;
    return NX_SUCCESS;
}
static nx_result_t setting(const void* ctx, nx_current_ref_setting_t* out) {
    const nx_gd_iref_t* s = ctx;
    const size_t n = sizeof(*out);
    if (!nx_io_dispatch_span(out, n, _Alignof(nx_current_ref_setting_t)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), out, n) ||
        nx_io_dispatch_overlap((const void*)(uintptr_t)(IREF_BASE + 0x300U), 4U,
                               out, n) ||
        nx_io_dispatch_overlap((const void*)(uintptr_t)GPIOB, 0x2cU, out, n) ||
        nx_io_dispatch_overlap((const void*)(uintptr_t)RCU_BASE, 0x100U, out,
                               n))
        return NX_ERROR_INVALID;
    nx_result_t rc = nx_gd_iref_ready(s);
    if (rc != NX_SUCCESS)
        return rc;
    uint32_t v = IREF_CTL;
    if (v != s->expected)
        return NX_ERROR_IO;
    uint32_t step = (v & IREF_CTL_SSEL) ? 8U : 1U;
    int32_t magnitude = (int32_t)((v & IREF_CTL_CSDT) * step);
    int32_t signed_ua = (v & IREF_CTL_SCMOD) ? -magnitude : magnitude;
    *out = (nx_current_ref_setting_t){.setpoint_ua =
                                          (v & IREF_CTL_CREN) ? signed_ua : 0,
                                      .step_ua = step,
                                      .max_magnitude_ua = 63U * step};
    return NX_SUCCESS;
}
const nx_current_ref_ops_t nx_gd_iref_ops = {.set = set, .setting = setting};
