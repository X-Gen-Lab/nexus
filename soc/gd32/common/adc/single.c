/**
 * \file            single.c
 * \brief           Bounded independent GD32 ADC0 calibration and conversion
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "gd_adc_ip.h"
#include "nexus/arch/arch.h"
#define ADC_GATES  (RCU_APB2EN_ADC0EN | RCU_APB2EN_ADC1EN | RCU_APB2EN_ADC2EN)
#define POLL_LIMIT 8192U

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool clocks(void) {
    return GD_ADC_SYSTEM_READY() &&
           (RCU_APB2EN & ADC_GATES) == RCU_APB2EN_ADC0EN &&
           GD_ADC_PAD_GATE != 0U && nx_gd_adc_clock_profile();
}
/* Both manuals hold the converter in reset while ADCON is low. */
static nx_result_t power_down(nx_gd_adc_t* s) {
    s->calibrated = false;
    if ((RCU_APB2EN & RCU_APB2EN_ADC0EN) == 0U)
        return NX_ERROR_IO;
    adc_disable(ADC0);
    nx_arch_dsb();
    if ((ADC_CTL1(ADC0) & (ADC_CTL1_ADCON | ADC_CTL1_CLB | ADC_CTL1_SWRCST)) !=
        0U)
        return NX_ERROR_IO;
    adc_flag_clear(ADC0, GD_ADC_FLAGS);
    s->converter = false;
    return NX_SUCCESS;
}
nx_result_t nx_gd_adc_close(nx_gd_adc_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    s->open = false;
    if (s->converter && power_down(s) != NX_SUCCESS)
        return NX_ERROR_IO;
    if (s->pad) {
        if (GD_ADC_PAD_GATE == 0U || (RCU_APB2EN & RCU_APB2EN_ADC0EN) == 0U)
            return NX_ERROR_IO;
        /* Only rank zero and channel ten were modified from their reset
         * values. Leave all other channel sampling fields untouched. */
        ADC_RSQ2(ADC0) &= ~UINT32_C(31);
        ADC_SAMPT0(ADC0) &= ~UINT32_C(7);
        if (!nx_gd_adc_restore(s) || (ADC_RSQ2(ADC0) & 31U) ||
            (ADC_SAMPT0(ADC0) & 7U))
            return NX_ERROR_IO;
        s->pad = false;
    }
    if (s->gpio_gate) {
        rcu_periph_clock_disable(RCU_GPIOC);
        if GD_ADC_PAD_GATE
            return NX_ERROR_IO;
        s->gpio_gate = false;
    }
    if (s->adc_gate) {
        rcu_periph_clock_disable(RCU_ADC0);
        if (RCU_APB2EN & RCU_APB2EN_ADC0EN)
            return NX_ERROR_IO;
        s->adc_gate = false;
    }
    return NX_SUCCESS;
}
static nx_result_t calibrate(nx_gd_adc_t* s, nx_time_us_t deadline) {
    const nx_time_us_t start = nx_time_now_us();
    /* 14 CK_ADC plus one tick of timebase quantization, also covering tSU. */
    if (start >= deadline || deadline - start <= GD_ADC_WARMUP_US)
        return NX_ERROR_TIMEOUT;
    s->converter = true;
    adc_enable(ADC0);
    if (!(ADC_CTL1(ADC0) & ADC_CTL1_ADCON))
        return NX_ERROR_IO;
    /* Take the warmup origin after ADCON has been observed. */
    nx_time_us_t stable;
    nx_result_t status =
        nx_deadline_finite_after(nx_time_now_us(), GD_ADC_WARMUP_US, &stable);
    if (status != NX_SUCCESS)
        return status;
    bool calibrating = false;
    for (unsigned attempt = 0; attempt < POLL_LIMIT; ++attempt) {
        nx_time_us_t now = nx_time_now_us();
        if (now < start || now >= deadline)
            break;
        if (!clocks() || !(ADC_CTL1(ADC0) & ADC_CTL1_ADCON))
            return NX_ERROR_IO;
        if (now < stable)
            continue;
        if (!calibrating) {
            /* SPL adc_calibration_enable has two unbounded waits. RSTCLB is
             * optional after power-on in both manuals; CLB self-clears. */
            ADC_CTL1(ADC0) |= ADC_CTL1_CLB;
            calibrating = true;
        } else if (!(ADC_CTL1(ADC0) & ADC_CTL1_CLB)) {
            s->calibrated = true;
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t nx_gd_adc_recalibrate(nx_gd_adc_t* s) {
    if (!s || !s->open || !clocks() || s->calibrated || ADC_CTL1(ADC0))
        return NX_ERROR_STATE;
    nx_time_us_t deadline;
    nx_result_t r =
        nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline);
    if (r != NX_SUCCESS)
        return r;
    r = calibrate(s, deadline);
    if (r != NX_SUCCESS && s->converter && power_down(s) != NX_SUCCESS)
        return NX_ERROR_IO;
    return r;
}
nx_result_t nx_gd_adc_prepare(nx_gd_adc_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->open || s->adc_gate || s->gpio_gate || s->converter || s->pad)
        return NX_ERROR_BUSY;
    if (!GD_ADC_SYSTEM_READY())
        return NX_ERROR_STATE;
    if (RCU_APB2EN & ADC_GATES)
        return NX_ERROR_BUSY;
    nx_time_us_t deadline;
    nx_result_t status =
        nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline);
    if (status != NX_SUCCESS)
        return status;
    s->adc_gate = true;
    rcu_periph_clock_enable(RCU_ADC0);
    nx_arch_dsb();
    if (!(RCU_APB2EN & RCU_APB2EN_ADC0EN)) {
        status = NX_ERROR_IO;
        goto failed;
    }
    if (!nx_gd_adc_clock_profile() || ADC_CTL0(ADC0) || ADC_CTL1(ADC0) ||
        ADC_OVSAMPCTL(ADC0) || (ADC_RSQ0(ADC0) & ADC_RSQ0_RL) ||
        (ADC_RSQ2(ADC0) & 31U) || (ADC_SAMPT0(ADC0) & 7U) || ADC_STAT(ADC0)) {
        status = NX_ERROR_BUSY;
        goto failed;
    }
    if (!GD_ADC_PAD_GATE) {
        s->gpio_gate = true;
        rcu_periph_clock_enable(RCU_GPIOC);
        nx_arch_dsb();
    }
    if (!GD_ADC_PAD_GATE) {
        status = NX_ERROR_IO;
        goto failed;
    }
    if (GPIO_LOCK(GPIOC) & GPIO_LOCK_LK0) {
        status = NX_ERROR_BUSY;
        goto failed;
    }
    s->pad = true;
    nx_gd_adc_connect(s);
    adc_routine_channel_config(ADC0, 0U, ADC_CHANNEL_10, GD_ADC_SAMPLE);
    if (!nx_gd_adc_pad_correct() || ADC_CTL1(ADC0) != GD_ADC_TRIGGER ||
        (ADC_RSQ2(ADC0) & 31U) != 10U || (ADC_SAMPT0(ADC0) & 7U) != 7U) {
        status = NX_ERROR_IO;
        goto failed;
    }
    status = calibrate(s, deadline);
    if (status == NX_SUCCESS) {
        s->open = true;
        return NX_SUCCESS;
    }
failed:
    return nx_gd_adc_close(s) == NX_SUCCESS ? status : NX_ERROR_IO;
}
static bool output(const nx_gd_adc_t* s, const void* p, size_t n,
                   size_t align) {
    return nx_io_dispatch_span(p, n, align) &&
           !nx_io_dispatch_overlap(s, sizeof(*s), p, n) &&
           !nx_io_dispatch_overlap((const void*)(uintptr_t)ADC0, GD_ADC_EXTENT,
                                   p, n) &&
           !nx_io_dispatch_overlap((const void*)(uintptr_t)GPIOC, 0x2CU, p,
                                   n) &&
           !nx_io_dispatch_overlap((const void*)(uintptr_t)RCU_BASE, 0x100U, p,
                                   n);
}
static nx_result_t info(const void* ctx, nx_adc_info_t* out) {
    const nx_gd_adc_t* s = ctx;
    if (!output(s, out, sizeof(*out), _Alignof(nx_adc_info_t)))
        return NX_ERROR_INVALID;
    if (!s->open)
        return NX_ERROR_STATE;
    *out = (nx_adc_info_t){
        .resolution_bits = 12, .reference_mv = 3300, .channel_count = 1};
    return NX_SUCCESS;
}
static nx_result_t sequence(const void* ctx, nx_adc_sequence_info_t* out) {
    const nx_gd_adc_t* s = ctx;
    if (!output(s, out, sizeof(*out), _Alignof(nx_adc_sequence_info_t)))
        return NX_ERROR_INVALID;
    if (!s->open)
        return NX_ERROR_STATE;
    *out = (nx_adc_sequence_info_t){.channel_count = 1,
                                    .scan_ticks = GD_ADC_SCAN_CLOCKS,
                                    .ticks_per_second = GD_ADC_CLOCK_HZ};
    return NX_SUCCESS;
}
static nx_result_t sample(void* ctx, uint16_t* samples, size_t capacity,
                          nx_time_us_t deadline, size_t* count) {
    nx_gd_adc_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!capacity || capacity > SIZE_MAX / sizeof(*samples) ||
        deadline == NX_DEADLINE_NEVER ||
        !output(s, samples, capacity * sizeof(*samples), _Alignof(uint16_t)) ||
        !output(s, count, sizeof(*count), _Alignof(size_t)) ||
        nx_io_dispatch_overlap(samples, capacity * sizeof(*samples), count,
                               sizeof(*count)))
        return NX_ERROR_INVALID;
    *count = 0;
    if (!s->open)
        return NX_ERROR_STATE;
    if (s->converter && !s->calibrated)
        return NX_ERROR_BUSY;
    if (!clocks())
        return NX_ERROR_IO;
    nx_time_us_t start = nx_time_now_us();
    if (start >= deadline)
        return NX_ERROR_TIMEOUT;
    nx_result_t status = NX_SUCCESS;
    if (!s->calibrated)
        status = calibrate(s, deadline);
    if (status == NX_SUCCESS &&
        (ADC_CTL1(ADC0) != (ADC_CTL1_ADCON | GD_ADC_TRIGGER) ||
         ADC_CTL0(ADC0) || ADC_OVSAMPCTL(ADC0) ||
         (ADC_RSQ0(ADC0) & ADC_RSQ0_RL) || (ADC_RSQ2(ADC0) & 31U) != 10U ||
         (ADC_SAMPT0(ADC0) & 7U) != 7U || !nx_gd_adc_pad_correct()))
        status = NX_ERROR_IO;
    if (status == NX_SUCCESS) {
        adc_flag_clear(ADC0, GD_ADC_FLAGS);
        adc_software_trigger_enable(ADC0, ADC_ROUTINE_CHANNEL);
        status = NX_ERROR_TIMEOUT;
        nx_time_us_t first_eoc = NX_DEADLINE_NEVER;
        for (unsigned attempt = 0; attempt < POLL_LIMIT; ++attempt) {
            nx_time_us_t now = nx_time_now_us();
            if (now < start || now >= deadline)
                break;
            if (!clocks()) {
                status = NX_ERROR_IO;
                break;
            }
            uint32_t flags = ADC_STAT(ADC0);
            if (flags & GD_ADC_OVERRUN) {
                status = NX_ERROR_IO;
                break;
            }
            if (flags & ADC_STAT_EOC) {
                nx_time_us_t observed = nx_time_now_us();
                if (observed >= deadline || observed < now)
                    break;
                if (first_eoc == NX_DEADLINE_NEVER)
                    first_eoc = observed;
                if (!nx_gd_adc_data_ready(first_eoc, observed))
                    continue;
                uint16_t value = adc_routine_data_read(ADC0);
                adc_flag_clear(ADC0, ADC_STAT_EOC);
                if (value > 4095U) {
                    status = NX_ERROR_IO;
                    break;
                }
                samples[0] = value;
                *count = 1;
                return NX_SUCCESS;
            }
        }
    }
    return s->converter && power_down(s) != NX_SUCCESS ? NX_ERROR_IO : status;
}
const nx_adc_ops_t nx_gd_adc_ops = {
    .info = info, .sample = sample, .sequence_info = sequence};
