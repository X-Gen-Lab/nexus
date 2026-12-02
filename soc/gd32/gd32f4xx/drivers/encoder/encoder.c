/**
 * \file encoder.c
 * \brief IRQ-free raw modulo-32 position with two filtered direct timer inputs.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "encoder.h"
#include "dispatch_checks.h"

#define INPUTS (TIMER_CHCTL2_CH0EN | TIMER_CHCTL2_CH1EN)
static const nx_gd_timer_input_hw_t hw = {TIMER4,
                                          GPIOA,
                                          RCU_AHB1EN_PAEN,
                                          GPIO_PIN_0 | GPIO_PIN_1,
                                          GPIO_CTL_CTL0 | GPIO_CTL_CTL1,
                                          GPIO_AFSEL0_SEL0 | GPIO_AFSEL0_SEL1,
                                          0x22U,
                                          RCU_APB1EN_TIMER4EN,
                                          RCU_TIMER4,
                                          RCU_TIMER4RST,
                                          TIMER4_IRQn};

static uint32_t counting(nx_encoder_mode_t mode) {
    switch (mode) {
        case NX_ENCODER_MODE_X2_A:
            return TIMER_QUAD_DECODER_MODE0;
        case NX_ENCODER_MODE_X2_B:
            return TIMER_QUAD_DECODER_MODE1;
        default:
            return TIMER_QUAD_DECODER_MODE2;
    }
}
static uint32_t polarity(const nx_gd_encoder_config_t* c) {
    return (c->invert_a ? TIMER_CHCTL2_CH0P : 0U) |
           (c->invert_b ? TIMER_CHCTL2_CH1P : 0U);
}
static uint32_t channels(const nx_gd_encoder_config_t* c) {
    return (TIMER_IC_SELECTION_DIRECTTI | (TIMER_IC_SELECTION_DIRECTTI << 8U)) |
           ((uint32_t)c->filter_a << 4U) | ((uint32_t)c->filter_b << 12U);
}
static bool base(const nx_gd_encoder_t* p) {
    return p && p->ready && nx_gd_timer_input_live(&hw) &&
           nx_gd_timer_input_pads_live(&hw) &&
           nx_gd_timer_input_quiet(hw.irq) &&
           TIMER_SMCFG(TIMER4) == counting(p->config->mode) &&
           TIMER_CHCTL0(TIMER4) == channels(p->config) &&
           TIMER_CHCTL1(TIMER4) == 0U &&
           (TIMER_CHCTL2(TIMER4) & ~INPUTS) == polarity(p->config) &&
           !(TIMER_CTL0(TIMER4) & ~(TIMER_CTL0_CEN | TIMER_CTL0_DIR)) &&
           TIMER_CTL1(TIMER4) == 0U && TIMER_DMAINTEN(TIMER4) == 0U &&
           TIMER_PSC(TIMER4) == 0U && TIMER_CAR(TIMER4) == UINT32_MAX;
}
nx_result_t nx_gd_encoder_prepare(nx_gd_encoder_t* p,
                                  const nx_gd_encoder_config_t* c) {
    if (!p || !c || c->mode < NX_ENCODER_MODE_X2_A ||
        c->mode > NX_ENCODER_MODE_X4 || c->filter_a > 15U || c->filter_b > 15U)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_gd_timer_input_acquire(&p->lease, &hw);
    if (r != NX_SUCCESS)
        return r;
    p->config = c;
    timer_autoreload_value_config(TIMER4, UINT32_MAX);
    timer_quadrature_decoder_mode_config(
        TIMER4, counting(c->mode),
        c->invert_a ? TIMER_IC_POLARITY_FALLING : TIMER_IC_POLARITY_RISING,
        c->invert_b ? TIMER_IC_POLARITY_FALLING : TIMER_IC_POLARITY_RISING);
    TIMER_CHCTL0(TIMER4) |=
        ((uint32_t)c->filter_a << 4U) | ((uint32_t)c->filter_b << 12U);
    nx_arch_dsb();
    p->ready = true;
    if (!base(p) || TIMER_CTL0(TIMER4) != 0U ||
        TIMER_CHCTL2(TIMER4) != polarity(c)) {
        p->ready = false;
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}
static nx_result_t start(void* ctx) {
    nx_gd_encoder_t* p = ctx;
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!base(p))
        return NX_ERROR_STATE;
    if (TIMER_CTL0(TIMER4) & TIMER_CTL0_CEN || TIMER_CHCTL2(TIMER4) & INPUTS)
        return NX_ERROR_BUSY;
    TIMER_CHCTL2(TIMER4) |= INPUTS;
    timer_enable(TIMER4);
    nx_arch_dsb();
    return (TIMER_CTL0(TIMER4) & TIMER_CTL0_CEN) &&
                   (TIMER_CHCTL2(TIMER4) & INPUTS) == INPUTS
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
static nx_result_t stop(void* ctx) {
    nx_gd_encoder_t* p = ctx;
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!p || !p->config || !nx_gd_timer_input_live(&hw))
        return NX_ERROR_STATE;
    timer_disable(TIMER4);
    TIMER_CHCTL2(TIMER4) &= ~INPUTS;
    nx_arch_dsb();
    return !(TIMER_CTL0(TIMER4) & TIMER_CTL0_CEN) &&
                   !(TIMER_CHCTL2(TIMER4) & INPUTS)
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
static bool output(const nx_gd_encoder_t* p, void* out, size_t n,
                   size_t alignment) {
    return nx_io_dispatch_span(out, n, alignment) &&
           !nx_io_dispatch_overlap(out, n, p, sizeof(*p)) &&
           !nx_io_dispatch_overlap(out, n, p->config, sizeof(*p->config)) &&
           !nx_io_dispatch_overlap(out, n, (const void*)(uintptr_t)TIMER4,
                                   0x54U) &&
           !nx_io_dispatch_overlap(out, n, (const void*)(uintptr_t)GPIOA,
                                   0x30U) &&
           !nx_io_dispatch_overlap(out, n, (const void*)(uintptr_t)RCU, 0x100U);
}
static nx_result_t read(void* ctx, nx_encoder_sample_t* out) {
    const nx_gd_encoder_t* p = ctx;
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!base(p))
        return NX_ERROR_STATE;
    if (!output(p, out, sizeof(*out), _Alignof(nx_encoder_sample_t)))
        return NX_ERROR_INVALID;
    const uint32_t count = timer_counter_read(TIMER4);
    *out =
        (nx_encoder_sample_t){.observed_at = nx_time_now_us(), .count = count};
    return NX_SUCCESS;
}
/* RM chapter 18 CH0CAPFLT: bypass, then consecutive equal samples at fDTS/div.
 */
static nx_encoder_filter_t filter(uint8_t code) {
    static const nx_encoder_filter_t filters[] = {
        {0, 0}, {1, 2}, {1, 4},  {1, 8},  {2, 6},  {2, 8},  {4, 6},  {4, 8},
        {8, 6}, {8, 8}, {16, 5}, {16, 6}, {16, 8}, {32, 5}, {32, 6}, {32, 8}};
    return filters[code];
}
static nx_result_t state(const void* ctx, nx_encoder_state_t* out) {
    const nx_gd_encoder_t* p = ctx;
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!base(p))
        return NX_ERROR_STATE;
    if (!output(p, out, sizeof(*out), _Alignof(nx_encoder_state_t)))
        return NX_ERROR_INVALID;
    *out = (nx_encoder_state_t){.filter_clock_hz = 16000000U,
                                .mode = p->config->mode,
                                .counter_bits = 32,
                                .filter_a = filter(p->config->filter_a),
                                .filter_b = filter(p->config->filter_b),
                                .running =
                                    (TIMER_CTL0(TIMER4) & TIMER_CTL0_CEN) &&
                                    (TIMER_CHCTL2(TIMER4) & INPUTS) == INPUTS};
    return NX_SUCCESS;
}
nx_result_t nx_gd_encoder_close(nx_gd_encoder_t* p) {
    if (!nx_gd_timer_input_task())
        return NX_ERROR_CONTEXT;
    if (!p)
        return NX_ERROR_INVALID;
    if (p->config) {
        nx_result_t r = stop(p);
        if (r != NX_SUCCESS)
            return r;
        p->config = NULL;
        p->ready = false;
    }
    return nx_gd_timer_input_release(&p->lease);
}
const nx_encoder_ops_t nx_gd_encoder_ops = {start, stop, read, state};
