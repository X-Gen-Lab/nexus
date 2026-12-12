/**
 * \file blocks.c
 * \brief GD32F470 continuous camera capture using two DMA memory banks
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "dci_internal.h"
#define BLOCK_PLAN (DMA_PLAN | DMA_CHXCTL_SBMEN | DMA_CHXCTL_CMEN)
enum { PROGRAMMING, TRANSFERRING, MASKING, CLEARING };
static const IRQn_Type vectors[] = {DCI_IRQn, DMA1_Channel1_IRQn};
static uint32_t addr(const nx_stream_fill_t* f) {
    return (uint32_t)(uintptr_t)f->data;
}
static uint32_t dma_address(unsigned i) {
    return i ? READ(CHM1) : READ(CHM0);
}
static void set_address(unsigned i, uint32_t value) {
    if (i)
        WRITE(CHM1, value);
    else
        WRITE(CHM0, value);
}
static uint32_t flags(void) {
    return (READ(DMA_INTF0(DMA1)) >> 6U) & DMA_FLAGS;
}
static bool owned(const nx_gd_dci_blocks_t* s) {
    if (!nx_gd_dci_domains() || !nx_gd_dci_direct_dma())
        return false;
    uint32_t ctl = READ(CHCTL), p = READ(CHP);
    bool programmed =
        (ctl & ~(uint32_t)(DMA_CHXCTL_CHEN | DMA_CHXCTL_MBS)) == BLOCK_PLAN;
    if (s->phase == TRANSFERRING && (!programmed || p != DMA_ADDR))
        return false;
    if (s->phase == MASKING && (p != DMA_ADDR || (!programmed && ctl)))
        return false;
    if (s->phase == PROGRAMMING &&
        ((p && p != DMA_ADDR) || (ctl && ctl != BLOCK_PLAN)))
        return false;
    if (s->phase == CLEARING && ((p && p != DMA_ADDR) || ctl))
        return false;
    for (unsigned i = 0; i < 2; i++) {
        uint32_t mem = dma_address(i);
        if (mem == addr(&s->targets[i]))
            continue;
        if (i == s->oldest && s->replacement_live &&
            mem == addr(&s->replacement))
            continue;
        if (mem || (s->phase != PROGRAMMING && s->phase != CLEARING))
            return false;
    }
    return nx_gd_dci_domains();
}
static void observe(nx_gd_dci_blocks_t* s) {
    if (!s || !s->stream || !nx_gd_dci_domains())
        return;
    uint32_t d = READ(DCI_STAT1) & CAMERA_EVENTS;
    if (d && nx_gd_dci_domains()) {
        s->camera_flags |= d;
        WRITE(DCI_INTC, d);
    }
    if (!owned(s))
        return;
    uint32_t f = flags();
    if (f && owned(s)) {
        s->flags |= f;
        if ((f & DMA_INTF_FTFIF) && s->completions < 2U)
            ++s->completions;
        WRITE(DMA_INTC0(DMA1), f << 6U);
    }
}
void nx_gd_dci_blocks_irq(nx_gd_dci_blocks_t* s) {
    observe(s);
}
static void terminal(nx_gd_dci_blocks_t* s, nx_result_t result) {
    if (!s->draining || s->result == NX_SUCCESS)
        s->result = result;
    s->draining = true;
    if (result != NX_SUCCESS && !s->loss) {
        nx_stream_note_loss(s->stream, 1);
        s->loss = true;
    }
}
static void errors(nx_gd_dci_blocks_t* s) {
    if ((s->flags & DMA_ERRORS) ||
        (s->camera_flags & (DCI_STAT1_ESEF | DCI_STAT1_OVRF)))
        terminal(s, NX_ERROR_IO);
}
static nx_result_t withdraw(nx_gd_dci_blocks_t* s, bool reset) {
    if (!nx_gd_dci_domains())
        return NX_ERROR_BUSY;
    observe(s);
    errors(s);
    WRITE(DCI_INTEN, 0);
    uint32_t ctl = READ(DCI_CTL);
    if (ctl & DCI_CTL_CAP)
        WRITE(DCI_CTL, ctl & ~(uint32_t)DCI_CTL_CAP);
    if (READ(DCI_INTEN) || !owned(s))
        return NX_ERROR_BUSY;
    uint32_t ch = READ(CHCTL);
    if (ch & DMA_CHXCTL_CHEN)
        WRITE(CHCTL, ch & ~(uint32_t)DMA_CHXCTL_CHEN);
    nx_arch_dsb();
    for (uint32_t i = 0; i < s->base.config->poll_limit &&
                         nx_gd_dci_domains() && (READ(CHCTL) & DMA_CHXCTL_CHEN);
         i++) {
    }
    if (!nx_gd_dci_domains() || (READ(CHCTL) & DMA_CHXCTL_CHEN) || !owned(s))
        return NX_ERROR_BUSY;
    if (s->phase == TRANSFERRING)
        s->phase = MASKING;
    WRITE(CHCTL, 0);
    if (READ(CHCTL) || !nx_gd_dci_domains() || !nx_gd_dci_detach() ||
        !nx_gd_dci_domains())
        return NX_ERROR_BUSY;
    if (reset) {
        rcu_periph_reset_enable(RCU_DCIRST);
        nx_arch_dsb();
        if (!(RCU_AHB2RST & RCU_AHB2RST_DCIRST))
            return NX_ERROR_BUSY;
        rcu_periph_reset_disable(RCU_DCIRST);
        nx_arch_dsb();
        if (!nx_gd_dci_domains() || READ(DCI_CTL) || READ(DCI_INTEN) ||
            (READ(DCI_STAT0) & DCI_STAT0_FV) || !nx_gd_dci_domains())
            return NX_ERROR_BUSY;
        s->base.initialized = false;
        s->base.format_owned = false;
        s->base.closing = true;
    } else {
        if (READ(DCI_CTL) & DCI_CTL_CAP)
            return NX_ERROR_BUSY;
        for (unsigned n = 0;
             n < 4U && nx_gd_dci_domains() && (READ(DCI_STAT0) & DCI_STAT0_FV);
             n++)
            (void)READ(DCI_DATA);
        if (!nx_gd_dci_domains() || (READ(DCI_STAT0) & DCI_STAT0_FV))
            return NX_ERROR_BUSY;
        WRITE(DCI_CTL, s->base.format);
        if (READ(DCI_CTL) != s->base.format || !nx_gd_dci_domains())
            return NX_ERROR_BUSY;
    }
    if (!owned(s))
        return NX_ERROR_BUSY;
    s->phase = CLEARING;
    set_address(0, 0);
    set_address(1, 0);
    WRITE(CHP, 0);
    WRITE(CHCNT, 0);
    observe(s);
    errors(s);
    nx_arch_dsb();
    if (READ(CHCTL) || READ(CHM0) || READ(CHM1) || READ(CHP) || READ(CHCNT) ||
        flags() || READ(DCI_INTEN) || (READ(DCI_STAT1) & CAMERA_EVENTS) ||
        (READ(DCI_STAT0) & DCI_STAT0_FV) ||
        (READ(DCI_CTL) & (DCI_CTL_CAP | DCI_CTL_DCIEN)) ||
        !nx_gd_dci_detach() || !owned(s) || !nx_gd_dci_domains())
        return NX_ERROR_BUSY;
    if (s->replacement_live) {
        nx_result_t r =
            nx_stream_post_abort(&s->base.posted, &s->replacement, true);
        if (r != NX_SUCCESS)
            return r;
        s->replacement_live = false;
    }
    while (s->count) {
        unsigned last = (s->oldest + s->count - 1U) % 2U;
        nx_result_t r =
            nx_stream_post_abort(&s->base.posted, &s->targets[last], true);
        if (r != NX_SUCCESS)
            return r;
        --s->count;
    }
    s->stream = NULL;
    s->draining = false;
    return NX_SUCCESS;
}
static bool in_window(const nx_gd_dci_blocks_t* s, nx_time_us_t since,
                      nx_time_us_t now) {
    /* A missing timestamp cannot prove that DMA stayed on the other bank. */
    return now != NX_DEADLINE_NEVER && now >= since &&
           now - since <= s->base.config->max_gap_us;
}
static nx_result_t advance(nx_gd_dci_blocks_t* s) {
    nx_time_us_t now = nx_time_now_us();
    if (!nx_gd_dci_domains() || !nx_gd_dci_live_pads() || !owned(s)) {
        terminal(s, NX_ERROR_IO);
        return NX_ERROR_IO;
    }
    observe(s);
    errors(s);
    if (s->draining)
        return s->result;
    uint32_t ctl = READ(CHCTL);
    unsigned current = (ctl & DMA_CHXCTL_MBS) ? 1U : 0U;
    if (!nx_gd_dci_domains() || !(ctl & DMA_CHXCTL_CHEN) ||
        (READ(DCI_CTL) & (DCI_CTL_DCIEN | DCI_CTL_CAP)) !=
            (DCI_CTL_DCIEN | DCI_CTL_CAP) ||
        !nx_gd_dci_domains()) {
        terminal(s, NX_ERROR_IO);
        return NX_ERROR_IO;
    }
    if (!in_window(s, s->observed, now) || s->completions > 1U ||
        (s->completions ? current == s->oldest : current != s->oldest)) {
        terminal(s, NX_ERROR_OVERFLOW);
        return NX_ERROR_OVERFLOW;
    }
    s->observed = now;
    if (!s->completions)
        return NX_ERROR_BUSY;
    if (!nx_stream_post_can_reserve(&s->base.posted)) {
        terminal(s, NX_ERROR_OVERFLOW);
        return NX_ERROR_OVERFLOW;
    }
    nx_result_t r = nx_stream_post_reserve(&s->base.posted, &s->replacement);
    if (r != NX_SUCCESS) {
        terminal(s, r);
        return r;
    }
    s->replacement_live = true;
    if (!owned(s) || ((READ(CHCTL) & DMA_CHXCTL_MBS) ? 1U : 0U) != current ||
        !nx_gd_dci_domains()) {
        terminal(s, NX_ERROR_OVERFLOW);
        return NX_ERROR_OVERFLOW;
    }
    set_address(s->oldest, addr(&s->replacement));
    nx_arch_dsb();
    observe(s);
    errors(s);
    if (s->draining)
        return s->result;
    if (dma_address(s->oldest) != addr(&s->replacement) || !owned(s) ||
        s->completions != 1U ||
        ((READ(CHCTL) & DMA_CHXCTL_MBS) ? 1U : 0U) != current ||
        !in_window(s, now, nx_time_now_us()) || !nx_gd_dci_domains()) {
        terminal(s, NX_ERROR_OVERFLOW);
        return NX_ERROR_OVERFLOW;
    }
    r = nx_stream_post_publish(&s->base.posted, &s->targets[s->oldest],
                               s->bytes, 0);
    if (r != NX_SUCCESS) {
        terminal(s, r);
        return r;
    }
    s->targets[s->oldest] = s->replacement;
    s->replacement_live = false;
    s->oldest = (uint8_t)current;
    s->completions = 0;
    s->flags = 0;
    s->camera_flags = 0;
    return NX_SUCCESS;
}
static nx_result_t blocks_service(void* ctx) {
    nx_gd_dci_blocks_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->stream)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    nx_result_t r = s->draining ? s->result : advance(s);
    if (s->draining) {
        nx_result_t joined = withdraw(s, false);
        r = joined == NX_SUCCESS ? s->result : joined;
    }
    nx_arch_irq_restore(lock);
    return r;
}
static nx_result_t start_blocks(void* ctx, nx_stream_t* stream) {
    nx_gd_dci_blocks_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->base.initialized || s->base.closing)
        return NX_ERROR_STATE;
    if (s->stream || !nx_gd_dci_idle(&s->base))
        return NX_ERROR_BUSY;
    nx_result_t r = nx_gd_dci_block_storage(s, stream);
    if (r != NX_SUCCESS)
        return r;
    size_t bytes = stream->slots[0].capacity;
    /* Four bytes per PCLK permits even a one-sample padded RAW line or short
     * JPEG frame. Reserve the DCI packer and four FIFO words, four DMA FIFO
     * words, and both AHB port beats before spending two service windows. */
    uint64_t rate = (uint64_t)s->base.config->pixel_clock_hz * 4U;
    uint64_t windows = (uint64_t)s->base.config->max_gap_us * 2U + 2U;
    if (bytes <= 44U || bytes > (size_t)65535U * 4U || bytes % 4U ||
        ((uint64_t)bytes - 44U) * 1000000U <= rate * windows)
        return NX_ERROR_INVALID;
    if (nx_time_now_us() == NX_DEADLINE_NEVER)
        return NX_ERROR_STATE;
    r = nx_stream_post_initialize(&s->base.posted, stream);
    if (r != NX_SUCCESS)
        return r;
    s->oldest = 0;
    s->count = 0;
    s->completions = 0;
    s->flags = s->camera_flags = 0;
    s->draining = s->loss = s->replacement_live = false;
    s->result = NX_SUCCESS;
    s->phase = PROGRAMMING;
    s->bytes = bytes;
    for (unsigned i = 0; i < 2; i++) {
        r = nx_stream_post_reserve(&s->base.posted, &s->targets[i]);
        if (r != NX_SUCCESS) {
            if (i)
                (void)nx_stream_post_abort(&s->base.posted, &s->targets[0],
                                           true);
            return r;
        }
        ++s->count;
    }
    s->stream = stream;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    WRITE(CHP, DMA_ADDR);
    set_address(0, addr(&s->targets[0]));
    set_address(1, addr(&s->targets[1]));
    WRITE(CHCNT, (uint32_t)(bytes / 4U));
    WRITE(CHCTL, BLOCK_PLAN);
    nx_arch_dsb();
    if (READ(CHCTL) != BLOCK_PLAN || READ(CHP) != DMA_ADDR ||
        dma_address(0) != addr(&s->targets[0]) ||
        dma_address(1) != addr(&s->targets[1]) || READ(CHCNT) != bytes / 4U ||
        (READ(DCI_STAT1) & CAMERA_EVENTS) || flags() ||
        !nx_gd_dci_direct_dma() || !nx_gd_dci_domains()) {
        terminal(s, NX_ERROR_IO);
        goto done;
    }
    s->phase = TRANSFERRING;
    WRITE(DCI_INTEN, DCI_STAT1_ESEF | DCI_STAT1_OVRF);
    NVIC_EnableIRQ(vectors[0]);
    NVIC_EnableIRQ(vectors[1]);
    WRITE(CHCTL, BLOCK_PLAN | DMA_CHXCTL_CHEN);
    if (!owned(s) || !NVIC_GetEnableIRQ(vectors[0]) ||
        !NVIC_GetEnableIRQ(vectors[1]) ||
        READ(DCI_INTEN) != (DCI_STAT1_ESEF | DCI_STAT1_OVRF) ||
        !(READ(CHCTL) & DMA_CHXCTL_CHEN) || !nx_gd_dci_domains()) {
        terminal(s, NX_ERROR_IO);
        goto done;
    }
    WRITE(DCI_CTL, s->base.format | DCI_CTL_DCIEN);
    s->observed = nx_time_now_us();
    if (s->observed == NX_DEADLINE_NEVER) {
        terminal(s, NX_ERROR_IO);
        goto done;
    }
    WRITE(DCI_CTL, s->base.format | DCI_CTL_DCIEN | DCI_CTL_CAP);
    nx_arch_dsb();
    if (READ(DCI_CTL) != (s->base.format | DCI_CTL_DCIEN | DCI_CTL_CAP) ||
        !nx_gd_dci_domains())
        terminal(s, NX_ERROR_IO);
done:
    nx_arch_irq_restore(lock);
    return s->result;
}
static nx_result_t stop_blocks(void* ctx) {
    nx_gd_dci_blocks_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->base.config)
        return NX_ERROR_STATE;
    if (!s->stream)
        return NX_SUCCESS;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    terminal(s, NX_SUCCESS);
    nx_result_t r = withdraw(s, false);
    nx_arch_irq_restore(lock);
    return r;
}
static nx_result_t recover_blocks(void* ctx) {
    nx_gd_dci_blocks_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->stream || !s->draining)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    nx_result_t r = withdraw(s, true);
    nx_arch_irq_restore(lock);
    return r;
}
nx_result_t nx_gd_dci_blocks_prepare(nx_gd_dci_blocks_t* s,
                                     const nx_gd_dci_config_t* c) {
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd_dci_blocks_t)) ||
        !nx_io_dispatch_span(c, sizeof(*c), _Alignof(nx_gd_dci_config_t)) ||
        !c->continuous || !c->max_gap_us || c->max_gap_us > 1000000U ||
        (c->frame_divisor != 1 && c->frame_divisor != 2 &&
         c->frame_divisor != 4) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c, sizeof(*c)) ||
        !c->region_count || c->region_count > SIZE_MAX / sizeof(*c->regions) ||
        !nx_io_dispatch_span(c->regions, c->region_count * sizeof(*c->regions),
                             _Alignof(nx_dma_memory_region_t)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c->regions,
                               c->region_count * sizeof(*c->regions)))
        return NX_ERROR_INVALID;
    if (s->stream)
        return NX_ERROR_BUSY;
    return nx_gd_dci_prepare(&s->base, c);
}
nx_result_t nx_gd_dci_blocks_close(nx_gd_dci_blocks_t* s) {
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->base.config)
        return NX_SUCCESS;
    s->base.closing = true;
    nx_result_t r = stop_blocks(s);
    return r == NX_SUCCESS ? nx_gd_dci_close(&s->base) : r;
}
const nx_capture_ops_t nx_gd_dci_blocks_ops = {.start_blocks = start_blocks,
                                               .service = blocks_service,
                                               .stop = stop_blocks,
                                               .recover = recover_blocks};
