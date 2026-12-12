/**
 * \file            tli.c
 * \brief           Single-plane GD32F470 scanout and EXMC-backed withdrawal
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "tli.h"
#include "../../system/pll240.h"
#include "../exmc/exmc_pads.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_tli.h"
#include "graphics_checks.h"
#include "nexus/arch/arch.h"

#define FLAGS  (TLI_INTF_LMF | TLI_INTF_FEF | TLI_INTF_TEF | TLI_INTF_LCRF)
#define ERRORS (TLI_INTF_FEF | TLI_INTF_TEF)
#define PROOF  (1U << 8)
#define BANKS                                                                  \
    (RCU_AHB1EN_PAEN | RCU_AHB1EN_PBEN | RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN |   \
     RCU_AHB1EN_PFEN | RCU_AHB1EN_PGEN)
#define ORIGIN UINT32_C(0xc0000000)
#define END    UINT32_C(0xc2000000)
#define ROW    1600U
#define WIDTH  800U
#define HEIGHT 480U
enum { IDLE, COMMIT, BLANK, FENCE };
static const IRQn_Type vectors[] = {TLI_IRQn, TLI_ER_IRQn};
static const uint32_t ports[] = {GPIOA, GPIOB, GPIOB, GPIOC,
                                 GPIOD, GPIOF, GPIOG, GPIOG};
static const uint16_t masks[] = {0x1958, 0xf00, 1,     0xc0,
                                 8,      0x400, 0x8c0, 0x1400};
static const uint8_t alternates[] = {14, 14, 9, 14, 14, 14, 14, 9};
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool clocks(void) {
    return nx_gd32_system_ready() && nx_gd32_pll240_ready() &&
           (RCU_AHB1EN & BANKS) == BANKS && !(RCU_AHB1RST & BANKS) &&
           (RCU_APB2EN & RCU_APB2EN_TLIEN) &&
           !(RCU_APB2RST & RCU_APB2RST_TLIRST);
}
static bool aliases(const void* p, size_t bytes, const void* q, size_t n) {
    return q && nx_graphics_overlap(p, bytes, q, n);
}
static bool control_storage(const nx_gd_tli_t* s, const void* p, size_t n) {
    if (!s || !s->config || !nx_graphics_span(p, n, 1U))
        return false;
    uintptr_t start = (uintptr_t)p, end = start + n;
    /* Writable descriptors and observations live in exact ZGT6 CPU SRAM. */
    if (!((start >= UINT32_C(0x20000000) && end <= UINT32_C(0x20070000)) ||
          (start >= UINT32_C(0x10000000) && end <= UINT32_C(0x10010000))))
        return false;
    const nx_gd_tli_config_t* c = s->config;
    nx_gd_sdram_t* owner = c->memory->owner;
    return !aliases(p, n, s, sizeof(*s)) && !aliases(p, n, c, sizeof(*c)) &&
           !aliases(p, n, c->pins, c->pin_count * sizeof(*c->pins)) &&
           !aliases(p, n, c->memory, sizeof(*c->memory)) &&
           !aliases(p, n, owner, sizeof(*owner)) &&
           !aliases(p, n, owner->config, sizeof(*owner->config)) &&
           !aliases(p, n, owner->config->pins,
                    owner->config->pin_count * sizeof(*owner->config->pins)) &&
           !aliases(p, n, owner->loan, sizeof(*owner->loan));
}
static bool independent(const nx_display_request_t* a, const void* p,
                        size_t n) {
    return !a || (!aliases(p, n, a, sizeof(*a)) &&
                  !aliases(p, n, a->operation.frame.data,
                           a->operation.frame.span_bytes));
}
static void set_cause(nx_display_request_t* q, nx_result_t reason) {
    if (q && q->base.result == NX_SUCCESS)
        q->base.result = reason;
}
static void settle(nx_display_request_t** slot) {
    nx_display_request_t* req = *slot;
    *slot = NULL;
    if (req)
        nx_request_settle(&req->base, req->base.result, 0);
}
static nx_result_t quarantine(nx_gd_tli_t* s, nx_result_t reason) {
    if (s->fault == NX_SUCCESS)
        s->fault = reason;
    s->closing = true;
    if (s->active) {
        set_cause(s->active, reason);
        (void)nx_request_transition(&s->active->base, NX_REQUEST_QUARANTINED);
    }
    if (s->pending) {
        set_cause(s->pending, reason);
        (void)nx_request_transition(&s->pending->base, NX_REQUEST_QUARANTINED);
    }
    return reason;
}
static void observe(nx_gd_tli_t* s) {
    uint32_t flags = TLI_INTF & FLAGS;
    if (flags) {
        TLI_INTC = flags;
        nx_arch_dsb();
    }
    s->events |= flags;
    if ((s->phase == COMMIT || s->phase == BLANK) &&
        (s->events & TLI_INTF_LCRF) && !(TLI_RL & (TLI_RL_RQR | TLI_RL_FBR)) &&
        !(TLI_STAT & TLI_STAT_VDE))
        s->events |= PROOF;
}
void nx_gd_tli_irq(nx_gd_tli_t* s) {
    if (s && s->vectors && clocks())
        observe(s);
}
/* Task masking serializes shadow writes, the command receipt and latched flags.
 * Clear stale completion before every new reload, preserving earlier errors. */
static nx_result_t program(nx_gd_tli_t* s, bool blank) {
    if (!clocks() || (TLI_RL & (TLI_RL_RQR | TLI_RL_FBR)))
        return NX_ERROR_BUSY;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    observe(s);
    s->events &= ERRORS;
    TLI_INTC = TLI_INTC_LCRC | TLI_INTC_LMC;
    nx_arch_dsb();
    if (TLI_INTF & (TLI_INTF_LCRF | TLI_INTF_LMF)) {
        nx_arch_irq_restore(guard);
        return NX_ERROR_IO;
    }
    if (blank) {
        tli_layer_disable(LAYER0);
        TLI_LxFBADDR(LAYER0) = 0;
    } else {
        const nx_frame_dma_view_t* f = &s->pending->operation.frame;
        tli_layer_parameter_struct layer = {
            .layer_window_leftpos = 160,
            .layer_window_rightpos = 959,
            .layer_window_toppos = 150,
            .layer_window_bottompos = 629,
            .layer_ppf = LAYER_PPF_RGB565,
            .layer_sa = 255,
            .layer_acf1 = LAYER_ACF1_SA,
            .layer_acf2 = LAYER_ACF2_SA,
            .layer_frame_bufaddr = (uint32_t)(uintptr_t)f->data,
            .layer_frame_buf_stride_offset = (uint16_t)f->stride,
            .layer_frame_line_length = ROW + 3,
            .layer_frame_total_line_number = HEIGHT};
        tli_layer_init(LAYER0, &layer);
        tli_layer_enable(LAYER0);
        s->frame_reachable = true;
    }
    s->phase = blank ? BLANK : COMMIT;
    s->stage_at = nx_time_now_us();
    tli_reload_config(TLI_FRAME_BLANK_RELOAD_EN);
    nx_arch_dsb();
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}
static bool matches(const nx_display_request_t* q) {
    if ((TLI_LxCTL(LAYER1) & TLI_LxCTL_LEN) || TLI_LxFBADDR(LAYER1))
        return false;
    if (!q)
        return !(TLI_LxCTL(LAYER0) & TLI_LxCTL_LEN) &&
               TLI_LxFBADDR(LAYER0) == 0U;
    return (TLI_LxCTL(LAYER0) & TLI_LxCTL_LEN) &&
           TLI_LxFBADDR(LAYER0) ==
               (uint32_t)(uintptr_t)q->operation.frame.data &&
           TLI_LxPPF(LAYER0) == LAYER_PPF_RGB565 &&
           TLI_LxFLLEN(LAYER0) ==
               ((uint32_t)q->operation.frame.stride << 16 | (ROW + 3U)) &&
           TLI_LxFTLN(LAYER0) == HEIGHT &&
           TLI_LxHPOS(LAYER0) == (959UL << 16 | 160U) &&
           TLI_LxVPOS(LAYER0) == (629UL << 16 | 150U);
}
static void deadlines(nx_gd_tli_t* s, nx_time_us_t now) {
    if (s->active && nx_deadline_expired(s->active->base.deadline, now)) {
        set_cause(s->active, NX_ERROR_TIMEOUT);
        s->abort_active = true;
    }
    if (s->pending && nx_deadline_expired(s->pending->base.deadline, now)) {
        set_cause(s->pending, NX_ERROR_TIMEOUT);
        s->abort_pending = true;
    }
}
static nx_result_t progress(nx_gd_tli_t* s) {
    if (!s || !s->live)
        return NX_ERROR_STATE;
    if (!clocks())
        return quarantine(s, NX_ERROR_IO);
    nx_time_us_t now = nx_time_now_us();
    deadlines(s, now);
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    observe(s);
    uint32_t ev = s->events;
    s->events &= ~ERRORS;
    nx_arch_irq_restore(guard);
    if (ev & ERRORS) {
        (void)quarantine(s, NX_ERROR_IO);
        s->closing = true;
    }
    if (s->phase == COMMIT || s->phase == BLANK) {
        if (!(ev & PROOF)) {
            /* Two missing timestamps compare equal but give no reload bound. */
            nx_time_us_t until;
            if (now < s->stage_at ||
                nx_deadline_finite_after(s->stage_at, s->config->drain_us,
                                         &until) != NX_SUCCESS ||
                nx_deadline_expired(until, now))
                return quarantine(s, NX_ERROR_TIMEOUT);
            return NX_ERROR_BUSY;
        }
        if (!matches(s->phase == COMMIT ? s->pending : NULL))
            return quarantine(s, NX_ERROR_IO);
        if (s->phase == COMMIT) {
            s->active = s->pending;
            s->pending = NULL;
            s->visible = true;
            s->abort_active = s->abort_pending;
            s->abort_pending = false;
            s->phase = IDLE;
        } else {
            s->visible = false;
            s->phase = FENCE;
        }
    }
    if (s->phase == FENCE) {
        nx_result_t r = nx_gd_sdram_graphics_fence(s->config->memory, s);
        if (r != NX_SUCCESS)
            return quarantine(s, r);
        s->frame_reachable = false;
        s->phase = IDLE;
        /* If the never-staged replacement was cancelled during blanking,
         * the first request still owns its unchanged frame and can resume. */
        if (s->pending && s->abort_pending && !s->closing && !s->abort_active &&
            s->active) {
            settle(&s->pending);
            s->abort_pending = false;
            s->pending = s->active;
            s->active = NULL;
        } else {
            settle(&s->active);
            s->abort_active = false;
        }
    }
    if (s->pending && (s->abort_pending || s->closing) && s->phase == IDLE) {
        if (s->closing)
            set_cause(s->pending, NX_ERROR_CANCELLED);
        settle(&s->pending);
        s->abort_pending = false;
    }
    if (s->active && (s->closing || s->abort_active || s->pending ||
                      s->fault != NX_SUCCESS)) {
        if (s->closing)
            set_cause(s->active, NX_ERROR_CANCELLED);
        (void)nx_request_transition(&s->active->base, NX_REQUEST_DRAINING);
        nx_result_t r = program(s, true);
        return r == NX_SUCCESS ? NX_ERROR_BUSY : quarantine(s, r);
    }
    if (s->pending) {
        if (!nx_gd_sdram_graphics_ready(s->config->memory, s))
            return quarantine(s, NX_ERROR_STATE);
        nx_result_t r = program(s, false);
        return r == NX_SUCCESS ? NX_ERROR_BUSY : quarantine(s, r);
    }
    if (!s->active && !s->frame_reachable)
        nx_gd_sdram_graphics_end(s->config->memory, s);
    return NX_SUCCESS;
}
static nx_result_t service(void* p) {
    return task() ? progress(p) : NX_ERROR_CONTEXT;
}
static nx_result_t query(void* p, uint8_t layer,
                         nx_display_constraints_t* out) {
    nx_gd_tli_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live)
        return NX_ERROR_STATE;
    if (layer)
        return NX_ERROR_UNSUPPORTED;
    if (!control_storage(s, out, sizeof(*out)) ||
        !independent(s->active, out, sizeof(*out)) ||
        !independent(s->pending, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    *out = (nx_display_constraints_t){.width = WIDTH,
                                      .height = HEIGHT,
                                      .address_alignment = 4U,
                                      .pitch_alignment = 4U,
                                      .maximum_pitch_bytes = 8188U,
                                      .formats = 1U << NX_IMAGE_RGB565,
                                      .layer = 0};
    return NX_SUCCESS;
}
static nx_result_t submit(void* p, nx_display_request_t* q) {
    nx_gd_tli_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live || s->closing || s->fault != NX_SUCCESS || !clocks() ||
        !nx_gd_sdram_graphics_ready(s->config->memory, s))
        return NX_ERROR_STATE;
    if (s->pending || s->phase != IDLE)
        return NX_ERROR_BUSY;
    if (!control_storage(s, q, sizeof(*q)) ||
        !independent(s->active, q, sizeof(*q)))
        return NX_ERROR_INVALID;
    const nx_frame_dma_view_t* f = &q->operation.frame;
    if (q->operation.layer || q->operation.format != NX_IMAGE_RGB565)
        return NX_ERROR_UNSUPPORTED;
    uintptr_t addr = (uintptr_t)f->data;
    if (addr < ORIGIN || addr >= END || addr % 4U ||
        f->span_bytes > END - addr || f->stride % 4U || f->stride > 8188U ||
        f->row_bytes != ROW || f->rows != HEIGHT ||
        nx_graphics_extent(WIDTH, HEIGHT, 2, f->stride, f->span_bytes) !=
            NX_SUCCESS ||
        !independent(s->active, f->data, f->span_bytes))
        return NX_ERROR_INVALID;
    if (nx_deadline_expired(q->base.deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    nx_result_t r = nx_gd_sdram_graphics_begin(s->config->memory, s);
    if (r != NX_SUCCESS)
        return r;
    r = nx_request_admit(&q->base, NX_REQUEST_ACTIVE);
    if (r == NX_SUCCESS)
        s->pending = q;
    else if (!s->active)
        nx_gd_sdram_graphics_end(s->config->memory, s);
    return r;
}
static nx_result_t cancel(void* p, nx_display_request_t* q) {
    nx_gd_tli_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live || !q || (s->active != q && s->pending != q))
        return NX_ERROR_STATE;
    set_cause(q, NX_ERROR_CANCELLED);
    if (s->active == q)
        s->abort_active = true;
    else
        s->abort_pending = true;
    (void)nx_request_transition(&q->base, NX_REQUEST_DRAINING);
    return NX_SUCCESS;
}
static nx_result_t snapshot(void* p, uint8_t layer,
                            nx_display_snapshot_t* out) {
    nx_gd_tli_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live)
        return NX_ERROR_STATE;
    if (layer)
        return NX_ERROR_UNSUPPORTED;
    if (!control_storage(s, out, sizeof(*out)) ||
        !independent(s->active, out, sizeof(*out)) ||
        !independent(s->pending, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    *out = (nx_display_snapshot_t){.first_failure = s->fault,
                                   .active = s->active != NULL,
                                   .visible = s->visible,
                                   .pending = s->pending != NULL,
                                   .closing = s->closing,
                                   .quarantined = s->fault != NX_SUCCESS,
                                   .layer = 0};
    return NX_SUCCESS;
}
static nx_result_t attach(void* p, const nx_irq_wake_t* wake, uint8_t ceiling) {
    nx_gd_tli_t* s = p;
    (void)ceiling;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live)
        return NX_ERROR_STATE;
    return wake ? NX_ERROR_UNSUPPORTED : NX_SUCCESS;
}
/* Store only registers this scope modifies. Layer 1 remains unused. */
static volatile uint32_t* register_word(unsigned i) {
    static const uint16_t offsets[] = {0x08, 0x0c, 0x10, 0x14, 0x18, 0x2c,
                                       0x40, 0x84, 0x88, 0x8c, 0x94, 0x98,
                                       0x9c, 0xa0, 0xac, 0xb0};
    return &REG32(TLI_BASE + offsets[i]);
}
static bool vectors_free(void) {
    for (unsigned i = 0; i < 2; ++i)
        if (NVIC_GetEnableIRQ(vectors[i]) || NVIC_GetPendingIRQ(vectors[i]) ||
            NVIC_GetActive(vectors[i]))
            return false;
    return true;
}
/* The exact selected role/AF wires must equal all eight masked pad groups. */
static bool selected_pads(const nx_gd_tli_config_t* c) {
    if (!c->pins || c->pin_count != 20U)
        return false;
    uint16_t found[8] = {0};
    for (size_t i = 0; i < c->pin_count; ++i) {
        const nx_gd_tli_pin_t* p = &c->pins[i];
        if (p->pin >= 16U)
            return false;
        uint16_t bit = (uint16_t)(1U << p->pin);
        size_t g = 0;
        while (g < 8U && (ports[g] != p->registers || alternates[g] != p->af))
            ++g;
        if (g == 8U || !(masks[g] & bit) || (found[g] & bit))
            return false;
        found[g] |= bit;
    }
    return true;
}
nx_result_t nx_gd_tli_admit(nx_gd_tli_t* s, const nx_gd_tli_config_t* c) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !c || !c->memory || !c->memory->owner || !selected_pads(c) ||
        c->drain_us != 50000U || c->priority >= 16U)
        return NX_ERROR_INVALID;
    return s->config ? NX_ERROR_BUSY : NX_SUCCESS;
}
nx_result_t nx_gd_tli_prepare(nx_gd_tli_t* s, const nx_gd_tli_config_t* c) {
    nx_result_t r = nx_gd_tli_admit(s, c);
    if (r != NX_SUCCESS)
        return r;
    if (!nx_gd32_system_ready() || !nx_gd32_pll240_ready() ||
        (RCU_AHB1EN & BANKS) != BANKS || (RCU_AHB1RST & BANKS) ||
        (RCU_APB2EN & RCU_APB2EN_TLIEN) || (RCU_APB2RST & RCU_APB2RST_TLIRST) ||
        !vectors_free())
        return NX_ERROR_BUSY;
    s->config = c;
    s->fault = NX_SUCCESS;
    s->closing = false;
    r = nx_gd_sdram_graphics_acquire(c->memory, s);
    if (r != NX_SUCCESS)
        return r;
    s->attached = true;
    s->gate = true;
    rcu_periph_clock_enable(RCU_TLI);
    nx_arch_dsb();
    if (!clocks())
        return NX_ERROR_IO;
    if ((TLI_CTL & TLI_CTL_TLIEN) || TLI_INTEN || TLI_INTF || TLI_RL ||
        (TLI_LxCTL(LAYER0) | TLI_LxCTL(LAYER1)) || TLI_LxFBADDR(LAYER0) ||
        TLI_LxFBADDR(LAYER1))
        return NX_ERROR_BUSY;
    if (!exmc_claim_pads(s->saved, &s->pads, ports, masks, 8U,
                         GPIO_OSPEED_50MHZ, alternates))
        return s->pads ? NX_ERROR_IO : NX_ERROR_BUSY;
    for (unsigned i = 0; i < 16U; ++i)
        s->registers[i] = *register_word(i);
    s->saved_lines = TLI_LxFTLN(LAYER0);
    s->programmed = true;
    tli_parameter_struct cfg = {.synpsz_hpsz = 9,
                                .synpsz_vpsz = 9,
                                .backpsz_hbpsz = 159,
                                .backpsz_vbpsz = 149,
                                .activesz_hasz = 959,
                                .activesz_vasz = 629,
                                .totalsz_htsz = 974,
                                .totalsz_vtsz = 669};
    tli_init(&cfg);
    tli_line_mark_set(0);
    nx_arch_dsb();
    if (TLI_SPSZ != (9U << 16 | 9U) || TLI_BPSZ != (159U << 16 | 149U) ||
        TLI_ASZ != (959U << 16 | 629U) || TLI_TSZ != (974U << 16 | 669U) ||
        TLI_LM != 0U || TLI_BGC != 0U ||
        (TLI_CTL &
         (TLI_CTL_HPPS | TLI_CTL_VPPS | TLI_CTL_DEPS | TLI_CTL_CLKPS)))
        return NX_ERROR_IO;
    for (unsigned i = 0; i < 2U; ++i)
        s->priority[i] = (uint8_t)NVIC_GetPriority(vectors[i]);
    s->vectors = true;
    for (unsigned i = 0; i < 2U; ++i) {
        NVIC_SetPriority(vectors[i], c->priority);
        NVIC_EnableIRQ(vectors[i]);
        nx_arch_dsb();
        if (NVIC_GetPriority(vectors[i]) != c->priority ||
            !NVIC_GetEnableIRQ(vectors[i]))
            return NX_ERROR_IO;
    }
    tli_interrupt_enable(FLAGS);
    tli_enable();
    nx_arch_dsb();
    if (TLI_INTEN != FLAGS || !(TLI_CTL & TLI_CTL_TLIEN))
        return NX_ERROR_IO;
    s->live = true;
    return NX_SUCCESS;
}
nx_result_t nx_gd_tli_close(nx_gd_tli_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    s->closing = true;
    if (s->live && (s->active || s->pending || s->frame_reachable)) {
        nx_result_t r = progress(s);
        if (r != NX_SUCCESS)
            return r;
        if (s->active || s->pending || s->frame_reachable)
            return NX_ERROR_BUSY;
    }
    if (s->programmed) {
        if (!clocks())
            return NX_ERROR_IO;
        tli_interrupt_disable(FLAGS);
        tli_disable();
        nx_arch_dsb();
        if (TLI_INTEN || (TLI_CTL & TLI_CTL_TLIEN))
            return NX_ERROR_IO;
        TLI_INTC = FLAGS;
        nx_arch_dsb();
        if (TLI_INTF & FLAGS)
            return NX_ERROR_IO;
    }
    if (s->vectors) {
        for (unsigned i = 0; i < 2U; ++i) {
            NVIC_DisableIRQ(vectors[i]);
            NVIC_ClearPendingIRQ(vectors[i]);
            nx_arch_dsb();
            if (NVIC_GetActive(vectors[i]) || NVIC_GetPendingIRQ(vectors[i]) ||
                NVIC_GetEnableIRQ(vectors[i]))
                return NX_ERROR_IO;
            NVIC_SetPriority(vectors[i], s->priority[i]);
            if (NVIC_GetPriority(vectors[i]) != s->priority[i])
                return NX_ERROR_IO;
        }
        s->vectors = false;
    }
    if (s->programmed) {
        if (!s->restoring) {
            for (unsigned i = 0; i < 16U; ++i)
                *register_word(i) = s->registers[i];
            TLI_LxFTLN(LAYER0) = s->saved_lines;
            tli_reload_config(TLI_REQUEST_RELOAD_EN);
            nx_arch_dsb();
            s->restoring = true;
        }
        if (TLI_RL & (TLI_RL_RQR | TLI_RL_FBR))
            return NX_ERROR_BUSY;
        for (unsigned i = 0; i < 16U; ++i)
            if (*register_word(i) != s->registers[i])
                return NX_ERROR_IO;
        if (TLI_LxFTLN(LAYER0) != s->saved_lines)
            return NX_ERROR_IO;
        TLI_INTC = FLAGS;
        nx_arch_dsb();
        if (TLI_INTF & FLAGS)
            return NX_ERROR_IO;
        s->programmed = false;
        s->restoring = false;
    }
    if (s->pads) {
        if ((RCU_AHB1EN & BANKS) != BANKS ||
            !exmc_restore_pads(s->saved, ports, masks, 8U))
            return NX_ERROR_IO;
        s->pads = false;
    }
    if (s->gate) {
        rcu_periph_clock_disable(RCU_TLI);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_TLIEN)
            return NX_ERROR_IO;
        s->gate = false;
    }
    if (s->attached) {
        nx_result_t r = nx_gd_sdram_graphics_release(s->config->memory, s);
        if (r != NX_SUCCESS)
            return r;
        s->attached = false;
    }
    *s = (nx_gd_tli_t){0};
    return NX_SUCCESS;
}
static nx_result_t stop(void* p) {
    return nx_gd_tli_close(p);
}
const nx_display_ops_t nx_gd_tli_ops = {query,    submit, service, cancel,
                                        snapshot, stop,   attach};
