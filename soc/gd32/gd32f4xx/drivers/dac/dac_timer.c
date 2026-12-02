/**
 * \file            dac_timer.c
 * \brief           GD32F470 DAC0 OUT0 with a 1 kHz TIMER5 update trigger
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dac_timer.h"
#include "dispatch_checks.h"
#include "gd32f4xx_dac.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"

#if !defined(GD32F470)
#error "Selected DAC timer mode is reviewed only for GD32F470"
#endif
#if !defined(NEXUS_CMSIS_HOST_MODEL)
#include "nexus_config.h"
_Static_assert(NEXUS_CLOCK_APB1_TIMER_HZ == 16000000U,
               "The DAC TIMER5 divisors require 16 MHz");
#endif

enum { TIMER_FREE, TIMER_GATE, TIMER_CONFIGURED, TIMER_RESET };
#define TIMER_HZ            UINT32_C(16000000)
#define OUTPUT_HZ           UINT32_C(1000)
#define TRIGGER_GUARD_TICKS 2U
#define PSC                 15U
#define PERIOD              999U
#define TIMER_CTL           (TIMER_CTL0(TIMER5))
#define TIMER_CR2           (TIMER_CTL1(TIMER5))
#define DAC_CTL             (DAC_CTL0(DAC0))

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool timer_clock(void) {
    return (RCU_APB1EN & RCU_APB1EN_TIMER5EN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_TIMER5RST) == 0U;
}

static bool dac_clock(void) {
    return (RCU_APB1EN & RCU_APB1EN_DACEN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_DACRST) == 0U;
}

static bool timer_period(void) {
    return timer_clock() && (TIMER_CTL & ~(uint32_t)TIMER_CTL0_CEN) == 0U &&
           TIMER_CR2 == TIMER_TRI_OUT_SRC_UPDATE && TIMER_PSC(TIMER5) == PSC &&
           TIMER_CAR(TIMER5) == PERIOD && TIMER_DMAINTEN(TIMER5) == 0U;
}

static bool active(const nx_gd32_dac_timer_t* state) {
    return state->armed && dac_clock() && nx_gd32_system_ready() &&
           (RCU_AHB1EN & RCU_AHB1EN_PAEN) != 0U &&
           (RCU_AHB1RST & RCU_AHB1RST_PARST) == 0U &&
           (GPIO_CTL(GPIOA) & (3U << 8U)) == (3U << 8U) &&
           (GPIO_PUD(GPIOA) & (3U << 8U)) == 0U && timer_period() &&
           (TIMER_CTL & TIMER_CTL0_CEN) != 0U &&
           DAC_CTL == (DAC_CTL0_DEN0 | DAC_CTL0_DTEN0);
}

nx_result_t nx_gd32_dac_timer_prepare(nx_gd32_dac_timer_t* state,
                                      const nx_gd32_dac_config_t* config) {
    if (!nx_io_dispatch_span(state, sizeof(*state),
                             _Alignof(nx_gd32_dac_timer_t)) ||
        !nx_io_dispatch_span(config, sizeof(*config),
                             _Alignof(nx_gd32_dac_config_t)) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config, sizeof(*config)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (config->channels != NX_DAC_CHANNEL_1 ||
        config->format != NX_DAC_FORMAT_U12_RIGHT || !config->output_buffer)
        return NX_ERROR_INVALID;
    if (state->timer_effects != TIMER_FREE ||
        (RCU_APB1EN & RCU_APB1EN_TIMER5EN) != 0U ||
        (RCU_APB1RST & RCU_APB1RST_TIMER5RST) != 0U)
        return NX_ERROR_BUSY;
    nx_result_t result = nx_gd32_dac_prepare(&state->output, config);
    if (result != NX_SUCCESS)
        return result;
    state->staged = config->idle_codes[0];
    state->timer_effects = TIMER_GATE;
    rcu_periph_clock_enable(RCU_TIMER5);
    nx_arch_dsb();
    if (!timer_clock())
        return NX_ERROR_IO;
    if (TIMER_CTL != 0U || TIMER_CR2 != 0U || TIMER_PSC(TIMER5) != 0U ||
        TIMER_CNT(TIMER5) != 0U || TIMER_INTF(TIMER5) != 0U ||
        TIMER_DMAINTEN(TIMER5) != 0U || TIMER_CAR(TIMER5) != UINT16_MAX)
        return NX_ERROR_BUSY;
    state->timer_effects = TIMER_CONFIGURED;
    timer_parameter_struct settings;
    timer_struct_para_init(&settings);
    settings.prescaler = PSC;
    settings.period = PERIOD;
    /* Transfer the prescaler before trigger detection. The initial UPG is
     * not a payload trigger. TIMER5 has no private ISR or DMA requests. */
    timer_init(TIMER5, &settings);
    TIMER_INTF(TIMER5) = 0U;
    timer_master_output_trigger_source_select(TIMER5, TIMER_TRI_OUT_SRC_UPDATE);
    nx_arch_dsb();
    return timer_period() && (TIMER_CTL & TIMER_CTL0_CEN) == 0U &&
                   TIMER_INTF(TIMER5) == 0U
               ? NX_SUCCESS
               : NX_ERROR_IO;
}

static bool independent(const nx_gd32_dac_timer_t* state, const void* out,
                        size_t size, size_t alignment) {
    return nx_io_dispatch_span(out, size, alignment) &&
           !nx_io_dispatch_overlap(out, size, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(out, size, state->output.config,
                                   sizeof(*state->output.config)) &&
           !nx_io_dispatch_overlap(
               out, size, (const void*)(uintptr_t)0x40000000U, 0x20000000U) &&
           !nx_io_dispatch_overlap(
               out, size, (const void*)(uintptr_t)0xe0000000U, 0x00100000U);
}

static nx_result_t info(const void* context, nx_dac_info_t* out) {
    const nx_gd32_dac_timer_t* state = context;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_dac_info_t)))
        return NX_ERROR_INVALID;
    nx_result_t result = nx_gd32_dac_ops.info(&state->output, out);
    if (result == NX_SUCCESS)
        out->timer_trigger = true;
    return result;
}

static nx_result_t write(void* context, uint8_t channel, uint16_t code) {
    nx_gd32_dac_timer_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->timer_effects != TIMER_CONFIGURED || state->output.faulted)
        return NX_ERROR_STATE;
    if (channel < 1U || channel > 2U || code > 4095U)
        return NX_ERROR_INVALID;
    if (channel != 1U)
        return NX_ERROR_PERMISSION;
    if (state->armed) {
        if (!active(state)) {
            state->output.faulted = true;
            return NX_ERROR_IO;
        }
        dac_data_set(DAC0, DAC_OUT0, DAC_ALIGN_12B_R, code);
        nx_arch_dsb();
        if (!active(state) || DAC_OUT0_R12DH(DAC0) != code) {
            state->output.faulted = true;
            return NX_ERROR_IO;
        }
    }
    state->staged = code;
    return NX_SUCCESS;
}

static nx_result_t check_deadline(nx_time_us_t deadline) {
    const nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER)
        return NX_ERROR_IO;
    return nx_deadline_expired(deadline, now) ? NX_ERROR_TIMEOUT : NX_SUCCESS;
}

static bool prime_timer(void) {
    /* UPG resets the prescaler phase and count before DAC observes TRGO. */
    TIMER_INTF(TIMER5) = 0U;
    nx_arch_dsb();
    if (TIMER_INTF(TIMER5) != 0U)
        return false;
    TIMER_SWEVG(TIMER5) = TIMER_SWEVG_UPG;
    nx_arch_dsb();
    if (TIMER_INTF(TIMER5) != TIMER_FLAG_UP)
        return false;
    TIMER_INTF(TIMER5) = 0U;
    nx_arch_dsb();
    return timer_period() && TIMER_CTL == 0U && TIMER_CNT(TIMER5) == 0U &&
           TIMER_INTF(TIMER5) == 0U;
}

static nx_result_t start(void* context, uint32_t frequency,
                         nx_time_us_t deadline) {
    nx_gd32_dac_timer_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (frequency != OUTPUT_HZ)
        return NX_ERROR_UNSUPPORTED;
    if (state->timer_effects != TIMER_CONFIGURED || state->output.faulted)
        return NX_ERROR_STATE;
    if (state->armed)
        return NX_ERROR_BUSY;
    if (!timer_period() || (TIMER_CTL & TIMER_CTL0_CEN) != 0U)
        return NX_ERROR_IO;
    nx_result_t result = nx_gd32_dac_ops.start(&state->output, 0U, deadline);
    if (result != NX_SUCCESS)
        return result;
    state->output.running = false;
    if (!prime_timer()) {
        state->output.faulted = true;
        return NX_ERROR_IO;
    }
    state->armed = true;
    /* DTSEL=000 is TIMER5_TRGO. Stage only after enabling trigger detection
     * so the first selected timer event, rather than CPU, publishes it. */
    dac_trigger_enable(DAC0, DAC_OUT0);
    nx_arch_dsb();
    result = NX_ERROR_IO;
    if (DAC_CTL == (DAC_CTL0_DEN0 | DAC_CTL0_DTEN0)) {
        dac_data_set(DAC0, DAC_OUT0, DAC_ALIGN_12B_R, state->staged);
        nx_arch_dsb();
        if (DAC_OUT0_R12DH(DAC0) == state->staged) {
            result = check_deadline(deadline);
            if (result == NX_SUCCESS) {
                timer_enable(TIMER5);
                nx_arch_dsb();
                result = active(state) ? check_deadline(deadline) : NX_ERROR_IO;
            }
        }
    }
    state->output.faulted = result != NX_SUCCESS;
    state->output.running = result == NX_SUCCESS;
    return result;
}

static nx_result_t withdraw(nx_gd32_dac_timer_t* state) {
    if (state->timer_effects == TIMER_CONFIGURED) {
        if (!timer_clock())
            return NX_ERROR_IO;
        timer_disable(TIMER5);
        nx_arch_dsb();
        if ((TIMER_CTL & TIMER_CTL0_CEN) != 0U)
            return NX_ERROR_IO;
    }
    if (state->armed) {
        if (!dac_clock())
            return NX_ERROR_IO;
        dac_trigger_disable(DAC0, DAC_OUT0);
        nx_arch_dsb();
        if (DAC_CTL != DAC_CTL0_DEN0)
            return NX_ERROR_IO;
        state->armed = false;
    }
    return NX_SUCCESS;
}

static nx_result_t observe_trigger_guard(nx_time_us_t deadline) {
    const nx_time_us_t begun = nx_time_now_us();
    if (begun == NX_DEADLINE_NEVER)
        return NX_ERROR_IO;
    /* Give an already accepted edge time to propagate before the idle store.
     * The guard applies to this fixed APB1 and microsecond timebase profile. */
    for (unsigned attempt = 0U; attempt < 128U; ++attempt) {
        const nx_time_us_t now = nx_time_now_us();
        if (now == NX_DEADLINE_NEVER || now < begun)
            return NX_ERROR_IO;
        if (nx_deadline_expired(deadline, now))
            break;
        if (now - begun >= TRIGGER_GUARD_TICKS)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t stop(void* context, nx_time_us_t deadline) {
    nx_gd32_dac_timer_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->output.config == NULL)
        return NX_SUCCESS;
    nx_result_t result = check_deadline(deadline);
    if (result != NX_SUCCESS)
        return result;
    const bool guarded = state->armed || state->output.faulted;
    result = withdraw(state);
    if (result != NX_SUCCESS) {
        state->output.faulted = true;
        return result;
    }
    state->output.running = false;
    state->output.faulted = true;
    if (guarded)
        result = observe_trigger_guard(deadline);
    if (result == NX_SUCCESS)
        result = nx_gd32_dac_ops.stop(&state->output, deadline);
    if (result == NX_SUCCESS)
        state->staged = state->output.config->idle_codes[0];
    return result;
}

static nx_result_t snapshot(const void* context, nx_dac_state_t* out) {
    const nx_gd32_dac_timer_t* state = context;
    if (!independent(state, out, sizeof(*out), _Alignof(nx_dac_state_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!state->armed)
        return nx_gd32_dac_ops.state(&state->output, out);
    if (!active(state))
        return NX_ERROR_IO;
    *out = (nx_dac_state_t){
        .output_codes = {(uint16_t)dac_output_value_get(DAC0, DAC_OUT0), 0U},
        .timer_clock_hz = TIMER_HZ,
        .trigger_divisor = TIMER_HZ / OUTPUT_HZ,
        .enabled_channels = NX_DAC_CHANNEL_1,
        .running = true,
        .faulted = state->output.faulted,
        .code_bits = 12U};
    return NX_SUCCESS;
}

nx_result_t nx_gd32_dac_timer_close(nx_gd32_dac_timer_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    state->output.faulted = true;
    nx_result_t result = withdraw(state);
    if (result != NX_SUCCESS)
        return result;
    state->output.running = false;
    if (state->timer_effects == TIMER_CONFIGURED) {
        rcu_periph_reset_enable(RCU_TIMER5RST);
        nx_arch_dsb();
        if ((RCU_APB1RST & RCU_APB1RST_TIMER5RST) == 0U)
            return NX_ERROR_IO;
        state->timer_effects = TIMER_RESET;
    }
    if (state->timer_effects == TIMER_RESET) {
        rcu_periph_reset_disable(RCU_TIMER5RST);
        nx_arch_dsb();
        if ((RCU_APB1RST & RCU_APB1RST_TIMER5RST) != 0U)
            return NX_ERROR_IO;
        state->timer_effects = TIMER_GATE;
    }
    if (state->timer_effects == TIMER_GATE) {
        rcu_periph_clock_disable(RCU_TIMER5);
        nx_arch_dsb();
        if ((RCU_APB1EN & RCU_APB1EN_TIMER5EN) != 0U)
            return NX_ERROR_IO;
        state->timer_effects = TIMER_FREE;
    }
    result = nx_gd32_dac_close(&state->output);
    if (result == NX_SUCCESS)
        *state = (nx_gd32_dac_timer_t){0};
    return result;
}

const nx_dac_ops_t nx_gd32_dac_timer_ops = {
    .info = info,
    .write = write,
    .start = start,
    .stop = stop,
    .state = snapshot,
};
