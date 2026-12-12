/**
 * \file            dac.c
 * \brief           Direct GD32 DAC writes and observed, retryable release
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dac.h"
#include "gd32f4xx_dac.h"
#include "gd32f4xx_provider.h"
#include "nexus/arch/arch.h"

enum {
    GPIO_GATE = 1U,
    DAC_GATE = 2U,
    DAC_OWNED = 4U,
    PADS = 8U,
    READY = 16U,
    ENABLED = 32U
};
/** \brief No scheduler, interrupt worker or concurrent control owns this port.
 */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
/** \brief A declared object cannot wrap or share mutable/config/MMIO storage.
 */
static bool span(const void* p, size_t n, size_t alignment) {
    return p != NULL && (uintptr_t)p % alignment == 0U &&
           n <= UINTPTR_MAX - (uintptr_t)p;
}
static bool overlap(const void* a, size_t an, const void* b, size_t bn) {
    return an > UINTPTR_MAX - (uintptr_t)a || bn > UINTPTR_MAX - (uintptr_t)b ||
           ((uintptr_t)a < (uintptr_t)b + bn &&
            (uintptr_t)b < (uintptr_t)a + an);
}
static bool external(const void* p, size_t n) {
    return !overlap(p, n, (const void*)(uintptr_t)DAC0, 0x38U) &&
           !overlap(p, n, (const void*)(uintptr_t)GPIOA, 0x2cU) &&
           !overlap(p, n, (const void*)(uintptr_t)RCU_BASE, 0xa4U);
}
static bool output(const nx_gd32_dac_t* s, const void* p, size_t n,
                   size_t alignment) {
    return span(p, n, alignment) && external(p, n) &&
           !overlap(p, n, s, sizeof(*s)) &&
           (s->config == NULL || !overlap(p, n, s->config, sizeof(*s->config)));
}
static uint16_t maximum(const nx_gd32_dac_config_t* c) {
    return c->format == NX_DAC_FORMAT_U8 ? 255U : 4095U;
}
static uint32_t fields(const nx_gd32_dac_config_t* c) {
    return ((c->channels & 1U) ? 3U << 8U : 0U) |
           ((c->channels & 2U) ? 3U << 10U : 0U);
}
static uint32_t pins(const nx_gd32_dac_config_t* c) {
    return ((c->channels & 1U) ? GPIO_PIN_4 : 0U) |
           ((c->channels & 2U) ? GPIO_PIN_5 : 0U);
}
static uint32_t enabled(const nx_gd32_dac_config_t* c) {
    return ((c->channels & 1U) ? DAC_CTL0_DEN0 : 0U) |
           ((c->channels & 2U) ? DAC_CTL0_DEN1 : 0U);
}
static uint32_t buffer_off(const nx_gd32_dac_config_t* c) {
    return c->output_buffer ? 0U : enabled(c) << 1U;
}
static bool hardware_live(const nx_gd32_dac_t* s) {
    if (!nx_gd32_system_ready() || (RCU_APB1EN & RCU_APB1EN_DACEN) == 0U ||
        (RCU_AHB1EN & RCU_AHB1EN_PAEN) == 0U ||
        (RCU_APB1RST & RCU_APB1RST_DACRST) != 0U ||
        (RCU_AHB1RST & RCU_AHB1RST_PARST) != 0U)
        return false;
    const nx_gd32_dac_config_t* c = s->config;
    const uint32_t expected =
        buffer_off(c) | ((s->effects & ENABLED) ? enabled(c) : 0U);
    return DAC_CTL0(DAC0) == expected &&
           (GPIO_CTL(GPIOA) & fields(c)) == fields(c) &&
           (GPIO_PUD(GPIOA) & fields(c)) == 0U;
}
static bool selected(const nx_gd32_dac_t* s) {
    return s->config != NULL && (s->effects & READY) != 0U;
}
static uint32_t alignment(const nx_gd32_dac_config_t* c) {
    return c->format == NX_DAC_FORMAT_U8         ? DAC_ALIGN_8B_R
           : c->format == NX_DAC_FORMAT_U12_LEFT ? DAC_ALIGN_12B_L
                                                 : DAC_ALIGN_12B_R;
}
static uint16_t encode(const nx_gd32_dac_config_t* c, uint16_t code) {
    if (c->format == NX_DAC_FORMAT_U12_LEFT)
        return (uint16_t)(code << 4U);
    return code;
}
static bool read_codes(const nx_gd32_dac_config_t* c, uint16_t codes[2]) {
    for (unsigned ch = 0U; ch < 2U; ++ch) {
        codes[ch] = 0U;
        if ((c->channels & (1U << ch)) == 0U)
            continue;
        uint16_t native = dac_output_value_get(DAC0, (uint8_t)ch);
        if (c->format == NX_DAC_FORMAT_U8 && (native & 15U) != 0U)
            return false;
        codes[ch] =
            c->format == NX_DAC_FORMAT_U8 ? (uint16_t)(native >> 4U) : native;
    }
    return true;
}
/** \brief A pair uses the supplier's one concurrent holding-register store. */
static nx_result_t store(nx_gd32_dac_t* s, uint8_t channels,
                         const uint16_t codes[2], nx_time_us_t deadline) {
    const nx_gd32_dac_config_t* c = s->config;
    if (channels == 3U)
        dac_concurrent_data_set(DAC0, alignment(c), encode(c, codes[0]),
                                encode(c, codes[1]));
    else {
        const uint8_t ch = (uint8_t)(channels == 1U ? 0U : 1U);
        dac_data_set(DAC0, ch, alignment(c), encode(c, codes[ch]));
    }
    nx_arch_dsb();
    for (unsigned attempt = 0U; attempt < 32U; ++attempt) {
        if (deadline != NX_DEADLINE_NEVER) {
            const nx_time_us_t now = nx_time_now_us();
            if (now == NX_DEADLINE_NEVER) {
                s->faulted = true;
                return NX_ERROR_IO;
            }
            if (nx_deadline_expired(deadline, now)) {
                s->faulted = true;
                return NX_ERROR_TIMEOUT;
            }
        }
        uint16_t actual[2];
        if (!hardware_live(s))
            break;
        if (read_codes(c, actual) &&
            ((channels & 1U) == 0U || actual[0] == codes[0]) &&
            ((channels & 2U) == 0U || actual[1] == codes[1])) {
            if (deadline != NX_DEADLINE_NEVER) {
                const nx_time_us_t now = nx_time_now_us();
                if (now == NX_DEADLINE_NEVER) {
                    s->faulted = true;
                    return NX_ERROR_IO;
                }
                if (nx_deadline_expired(deadline, now)) {
                    s->faulted = true;
                    return NX_ERROR_TIMEOUT;
                }
            }
            return NX_SUCCESS;
        }
    }
    s->faulted = true;
    return NX_ERROR_IO;
}
nx_result_t nx_gd32_dac_prepare(nx_gd32_dac_t* s,
                                const nx_gd32_dac_config_t* c) {
    if (!span(s, sizeof(*s), _Alignof(nx_gd32_dac_t)) ||
        !external(s, sizeof(*s)) ||
        !span(c, sizeof(*c), _Alignof(nx_gd32_dac_config_t)) ||
        !external(c, sizeof(*c)) || overlap(s, sizeof(*s), c, sizeof(*c)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (c->channels == 0U || (c->channels & ~3U) != 0U ||
        (c->format != NX_DAC_FORMAT_U8 &&
         c->format != NX_DAC_FORMAT_U12_RIGHT &&
         c->format != NX_DAC_FORMAT_U12_LEFT) ||
        c->idle_codes[0] > maximum(c) || c->idle_codes[1] > maximum(c))
        return NX_ERROR_INVALID;
    if (s->config != NULL || s->effects != 0U)
        return NX_ERROR_BUSY;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    if ((RCU_APB1EN & RCU_APB1EN_DACEN) != 0U ||
        (RCU_APB1RST & RCU_APB1RST_DACRST) != 0U ||
        (RCU_AHB1RST & RCU_AHB1RST_PARST) != 0U)
        return NX_ERROR_BUSY;
    s->config = c;
    s->effects = DAC_GATE;
    rcu_periph_clock_enable(RCU_DAC);
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_DACEN) == 0U)
        return NX_ERROR_IO;
    if (DAC_CTL0(DAC0) != 0U || DAC_STAT0(DAC0) != 0U)
        return NX_ERROR_BUSY;
    s->effects |= DAC_OWNED;
    if ((RCU_AHB1EN & RCU_AHB1EN_PAEN) == 0U) {
        s->effects |= GPIO_GATE;
        rcu_periph_clock_enable(RCU_GPIOA);
        nx_arch_dsb();
        if ((RCU_AHB1EN & RCU_AHB1EN_PAEN) == 0U)
            return NX_ERROR_IO;
    }
    if ((GPIO_LOCK(GPIOA) & GPIO_LOCK_LKK) != 0U &&
        (GPIO_LOCK(GPIOA) & pins(c)) != 0U)
        return NX_ERROR_BUSY;
    s->saved_mode = GPIO_CTL(GPIOA) & fields(c);
    s->saved_pull = GPIO_PUD(GPIOA) & fields(c);
    s->effects |= PADS;
    gpio_mode_set(GPIOA, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, pins(c));
    for (uint8_t ch = 0U; ch < 2U; ++ch) {
        if ((c->channels & (1U << ch)) == 0U)
            continue;
        if (c->output_buffer)
            dac_output_buffer_enable(DAC0, ch);
        else
            dac_output_buffer_disable(DAC0, ch);
    }
    nx_arch_dsb();
    if (!hardware_live(s))
        return NX_ERROR_IO;
    nx_result_t result =
        store(s, c->channels, c->idle_codes, NX_DEADLINE_NEVER);
    if (result == NX_SUCCESS) {
        s->effects |= READY;
        s->running = false;
        s->faulted = false;
    }
    return result;
}
static nx_result_t info(const void* context, nx_dac_info_t* out) {
    const nx_gd32_dac_t* s = context;
    if (!output(s, out, sizeof(*out), _Alignof(nx_dac_info_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!selected(s))
        return NX_ERROR_STATE;
    const nx_gd32_dac_config_t* c = s->config;
    *out =
        (nx_dac_info_t){.format = c->format,
                        .wave = NX_DAC_WAVE_NONE,
                        .maximum_code = maximum(c),
                        .channel_mask = c->channels,
                        .output_buffer = c->output_buffer,
                        .code_bits = c->format == NX_DAC_FORMAT_U8 ? 8U : 12U};
    return NX_SUCCESS;
}
static nx_result_t write_code(void* context, uint8_t channel, uint16_t code) {
    nx_gd32_dac_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!selected(s) || s->faulted)
        return NX_ERROR_STATE;
    if (channel < 1U || channel > 2U || code > maximum(s->config))
        return NX_ERROR_INVALID;
    const uint8_t mask = (uint8_t)(1U << (channel - 1U));
    if ((mask & s->config->channels) == 0U)
        return NX_ERROR_PERMISSION;
    if (!hardware_live(s)) {
        s->faulted = true;
        return NX_ERROR_IO;
    }
    uint16_t codes[2] = {0U, 0U};
    codes[channel - 1U] = code;
    return store(s, mask, codes, NX_DEADLINE_NEVER);
}
static nx_result_t pair(void* context, uint16_t first, uint16_t second) {
    nx_gd32_dac_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!selected(s) || s->faulted)
        return NX_ERROR_STATE;
    if (first > maximum(s->config) || second > maximum(s->config))
        return NX_ERROR_INVALID;
    if (s->config->channels != 3U)
        return NX_ERROR_PERMISSION;
    if (!hardware_live(s)) {
        s->faulted = true;
        return NX_ERROR_IO;
    }
    const uint16_t codes[2] = {first, second};
    return store(s, 3U, codes, NX_DEADLINE_NEVER);
}
static nx_result_t start(void* context, uint32_t hz, nx_time_us_t deadline) {
    nx_gd32_dac_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!selected(s) || s->faulted)
        return NX_ERROR_STATE;
    if (hz != 0U)
        return NX_ERROR_INVALID;
    if (s->running)
        return NX_ERROR_BUSY;
    if (!hardware_live(s))
        return NX_ERROR_IO;
    nx_time_us_t now = nx_time_now_us(), until;
    if (nx_deadline_finite_after(now, 10U, &until) != NX_SUCCESS)
        return NX_ERROR_EXHAUSTED;
    if (nx_deadline_expired(deadline, now) ||
        (deadline != NX_DEADLINE_NEVER && until >= deadline))
        return NX_ERROR_TIMEOUT;
    s->effects |= ENABLED;
    for (uint8_t ch = 0U; ch < 2U; ++ch)
        if ((s->config->channels & (1U << ch)) != 0U)
            dac_enable(DAC0, ch);
    nx_arch_dsb();
    if (!hardware_live(s)) {
        s->faulted = true;
        return NX_ERROR_IO;
    }
    now = nx_time_now_us();
    if (nx_deadline_finite_after(now, 10U, &until) != NX_SUCCESS) {
        s->faulted = true;
        return NX_ERROR_EXHAUSTED;
    }
    const nx_time_us_t begun = now;
    for (unsigned attempt = 0U; attempt < 4096U; ++attempt) {
        now = nx_time_now_us();
        if (now == NX_DEADLINE_NEVER || now < begun || !hardware_live(s)) {
            s->faulted = true;
            return NX_ERROR_IO;
        }
        if (nx_deadline_expired(deadline, now))
            break;
        if (now >= until) {
            s->running = true;
            return NX_SUCCESS;
        }
    }
    s->faulted = true;
    return NX_ERROR_TIMEOUT;
}
static nx_result_t stop(void* context, nx_time_us_t deadline) {
    nx_gd32_dac_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->config == NULL)
        return NX_SUCCESS;
    if (!selected(s))
        return NX_ERROR_STATE;
    if (!hardware_live(s)) {
        s->faulted = true;
        return NX_ERROR_IO;
    }
    nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER)
        return NX_ERROR_IO;
    if (nx_deadline_expired(deadline, now))
        return NX_ERROR_TIMEOUT;
    nx_result_t result =
        store(s, s->config->channels, s->config->idle_codes, deadline);
    if (result == NX_SUCCESS) {
        s->running = false;
        s->faulted = false;
    }
    return result;
}
static nx_result_t snapshot(const void* context, nx_dac_state_t* out) {
    const nx_gd32_dac_t* s = context;
    if (!output(s, out, sizeof(*out), _Alignof(nx_dac_state_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!selected(s))
        return NX_ERROR_STATE;
    if (!hardware_live(s))
        return NX_ERROR_IO;
    nx_dac_state_t value = {
        .running = s->running,
        .faulted = s->faulted,
        .enabled_channels = (s->effects & ENABLED) ? s->config->channels : 0U,
        .code_bits = s->config->format == NX_DAC_FORMAT_U8 ? 8U : 12U};
    if (!read_codes(s->config, value.output_codes))
        return NX_ERROR_IO;
    *out = value;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_dac_close(nx_gd32_dac_t* s) {
    if (!span(s, sizeof(*s), _Alignof(nx_gd32_dac_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->config == NULL)
        return NX_SUCCESS;
    const nx_gd32_dac_config_t* c = s->config;
    if ((s->effects & DAC_OWNED) != 0U) {
        if ((RCU_APB1EN & RCU_APB1EN_DACEN) == 0U ||
            (RCU_APB1RST & RCU_APB1RST_DACRST) != 0U)
            return NX_ERROR_IO;
        for (uint8_t ch = 0U; ch < 2U; ++ch)
            if ((c->channels & (1U << ch)) != 0U)
                dac_disable(DAC0, ch);
        nx_arch_dsb();
        if ((DAC_CTL0(DAC0) & enabled(c)) != 0U)
            return NX_ERROR_IO;
        s->running = false;
        for (uint8_t ch = 0U; ch < 2U; ++ch)
            if ((c->channels & (1U << ch)) != 0U)
                dac_output_buffer_enable(DAC0, ch);
        nx_arch_dsb();
        if (DAC_CTL0(DAC0) != 0U)
            return NX_ERROR_IO;
        s->effects &= (uint8_t) ~(DAC_OWNED | READY | ENABLED);
    }
    if ((s->effects & PADS) != 0U) {
        if ((RCU_AHB1EN & RCU_AHB1EN_PAEN) == 0U ||
            (RCU_AHB1RST & RCU_AHB1RST_PARST) != 0U)
            return NX_ERROR_IO;
        GPIO_CTL(GPIOA) = (GPIO_CTL(GPIOA) & ~fields(c)) | s->saved_mode;
        GPIO_PUD(GPIOA) = (GPIO_PUD(GPIOA) & ~fields(c)) | s->saved_pull;
        nx_arch_dsb();
        if ((GPIO_CTL(GPIOA) & fields(c)) != s->saved_mode ||
            (GPIO_PUD(GPIOA) & fields(c)) != s->saved_pull)
            return NX_ERROR_IO;
        s->effects &= (uint8_t)~PADS;
    }
    if ((s->effects & DAC_GATE) != 0U) {
        rcu_periph_clock_disable(RCU_DAC);
        nx_arch_dsb();
        if ((RCU_APB1EN & RCU_APB1EN_DACEN) != 0U)
            return NX_ERROR_IO;
        s->effects &= (uint8_t)~DAC_GATE;
    }
    if ((s->effects & GPIO_GATE) != 0U) {
        rcu_periph_clock_disable(RCU_GPIOA);
        nx_arch_dsb();
        if ((RCU_AHB1EN & RCU_AHB1EN_PAEN) != 0U)
            return NX_ERROR_IO;
        s->effects &= (uint8_t)~GPIO_GATE;
    }
    s->config = NULL;
    s->faulted = false;
    return NX_SUCCESS;
}
const nx_dac_ops_t nx_gd32_dac_ops = {info, write_code, pair,    start,
                                      NULL, stop,       snapshot};
