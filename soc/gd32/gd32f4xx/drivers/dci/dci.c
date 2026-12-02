/**
 * \file dci.c
 * \brief GD32F470 DCI capture on DMA1 channel 1 request 1
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "dci_internal.h"
static const uint32_t banks[] = {GPIOA, GPIOB, GPIOC};
static const uint32_t pins[] = {
    GPIO_PIN_4 | GPIO_PIN_6, GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9,
    GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_11};
static const IRQn_Type irqs[] = {DCI_IRQn, DMA1_Channel1_IRQn};
_Static_assert(DCI_BASE == 0x50050000U && DCI_IRQn == 78 &&
                   DMA1_Channel1_IRQn == 57,
               "GD32F470 DCI/DMA vectors");
bool nx_gd_dci_task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
bool nx_gd_dci_domains(void) {
    return nx_gd32_system_ready() &&
           (RCU_CTL & (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB)) ==
               (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB) &&
           !(RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC)) &&
           (RCU_AHB1EN & RCU_AHB1EN_DMA1EN) &&
           !(RCU_AHB1RST & RCU_AHB1RST_DMA1RST) &&
           (RCU_AHB2EN & RCU_AHB2EN_DCIEN) &&
           !(RCU_AHB2RST & RCU_AHB2RST_DCIRST);
}
static bool pin_domain(unsigned i) {
    return (RCU_AHB1EN & (1U << i)) && !(RCU_AHB1RST & (1U << i));
}
static bool pin_lock(uint32_t b, uint32_t mask) {
    return (GPIO_LOCK(b) & GPIO_LOCK_LKK) && (GPIO_LOCK(b) & mask);
}
static uint32_t spread(uint32_t mask, unsigned width, uint32_t bits) {
    uint32_t v = 0;
    for (unsigned n = 0; n < 32U / width; n++)
        if (mask & (1U << n))
            v |= bits << (n * width);
    return v;
}
static void field(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
}
static bool pad(nx_gd_dci_t* s, unsigned i, bool acquire) {
    uint32_t b = banks[i], m = pins[i], mask = spread(m, 2U, 3U);
    nx_gd_dci_pads_t* p = &s->pads[i];
    if (!pin_domain(i) || pin_lock(b, m))
        return false;
    uint32_t a[2] = {spread(m & 255U, 4U, 15U), spread(m >> 8U, 4U, 15U)};
    if (acquire) {
        p->mode = GPIO_CTL(b) & mask;
        p->pull = GPIO_PUD(b) & mask;
        p->af[0] = GPIO_AFSEL0(b) & a[0];
        p->af[1] = GPIO_AFSEL1(b) & a[1];
        p->owned = true;
    }
    uint32_t af[2] = {acquire ? spread(m & 255U, 4U, 13U) : p->af[0],
                      acquire ? spread(m >> 8U, 4U, 13U) : p->af[1]};
    uint32_t mode = acquire ? spread(m, 2U, 2U) : p->mode,
             pull = acquire ? 0 : p->pull;
    field(&GPIO_CTL(b), mask, 0);
    field(&GPIO_PUD(b), mask, pull);
    field(&GPIO_AFSEL0(b), a[0], af[0]);
    field(&GPIO_AFSEL1(b), a[1], af[1]);
    field(&GPIO_CTL(b), mask, mode);
    nx_arch_dsb();
    return pin_domain(i) && (GPIO_CTL(b) & mask) == mode &&
           (GPIO_PUD(b) & mask) == pull && (GPIO_AFSEL0(b) & a[0]) == af[0] &&
           (GPIO_AFSEL1(b) & a[1]) == af[1];
}
bool nx_gd_dci_live_pads(void) {
    for (unsigned i = 0; i < 3; i++) {
        uint32_t b = banks[i], m = pins[i];
        if (!pin_domain(i) ||
            (GPIO_CTL(b) & spread(m, 2U, 3U)) != spread(m, 2U, 2U) ||
            (GPIO_PUD(b) & spread(m, 2U, 3U)) ||
            (GPIO_AFSEL0(b) & spread(m & 255U, 4U, 15U)) !=
                spread(m & 255U, 4U, 13U) ||
            (GPIO_AFSEL1(b) & spread(m >> 8U, 4U, 15U)) !=
                spread(m >> 8U, 4U, 13U))
            return false;
    }
    return true;
}
static bool irq_free(IRQn_Type v) {
    return !NVIC_GetEnableIRQ(v) && !NVIC_GetPendingIRQ(v) &&
           !NVIC_GetActive(v);
}
bool nx_gd_dci_detach(void) {
    for (unsigned i = 0; i < 2; i++) {
        NVIC_DisableIRQ(irqs[i]);
        NVIC_ClearPendingIRQ(irqs[i]);
    }
    nx_arch_dsb();
    return irq_free(irqs[0]) && irq_free(irqs[1]);
}
static uint32_t dma_flags(void) {
    return (READ(DMA_INTF0(DMA1)) >> 6U) & DMA_FLAGS;
}
enum { DMA_ARMING, DMA_RUNNING, DMA_MASKING, DMA_CLEARING };
/* A zero address is only attributable to this owner before arm or after
 * both sources were detached. Never consume another channel plan's W1C. */
static bool lane_owned(const nx_gd_dci_t* s) {
    if (!nx_gd_dci_domains())
        return false;
    uint32_t ctl = READ(CHCTL), periph = READ(CHP), memory = READ(CHM0);
    uint32_t target = (uint32_t)(uintptr_t)s->fill.data;
    bool complete = periph == DMA_ADDR && memory == target;
    bool partial =
        (!periph || periph == DMA_ADDR) && (!memory || memory == target);
    bool plan = (ctl & ~(uint32_t)DMA_CHXCTL_CHEN) == DMA_PLAN;
    if (READ(CHM1) || !nx_gd_dci_direct_dma() || !nx_gd_dci_domains())
        return false;
    switch (s->dma_phase) {
        case DMA_RUNNING:
            return complete && plan;
        case DMA_MASKING:
            return complete && (plan || ctl == 0U);
        case DMA_CLEARING:
            return partial && ctl == 0U;
        default:
            return partial && (ctl == 0U || ctl == DMA_PLAN);
    }
}
static void observe(nx_gd_dci_t* s) {
    if (!s || !s->armed || !nx_gd_dci_domains())
        return;
    uint32_t d = READ(DCI_STAT1) & CAMERA_EVENTS;
    uint32_t f = s->dma_phase != DMA_ARMING && lane_owned(s) ? dma_flags() : 0U;
    if (!nx_gd_dci_domains())
        return;
    s->frame_events |= d;
    if (d)
        WRITE(DCI_INTC, d);
    if (f && lane_owned(s)) {
        s->dma_events |= f;
        WRITE(DMA_INTC0(DMA1), f << 6U);
    }
}
void nx_gd_dci_irq(nx_gd_dci_t* s) {
    observe(s);
}
void nx_gd_dci_dma_irq(nx_gd_dci_t* s) {
    observe(s);
}
nx_result_t nx_gd_dci_prepare(nx_gd_dci_t* s, const nx_gd_dci_config_t* c) {
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd_dci_t)) ||
        !nx_io_dispatch_span(c, sizeof(*c), _Alignof(nx_gd_dci_config_t)) ||
        !c->region_count || c->region_count > SIZE_MAX / sizeof(*c->regions) ||
        !nx_io_dispatch_span(c->regions, c->region_count * sizeof(*c->regions),
                             _Alignof(nx_dma_memory_region_t)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c->regions,
                               c->region_count * sizeof(*c->regions)) ||
        !c->poll_limit || !c->pixel_clock_hz || c->pixel_clock_hz > 1000000U ||
        c->priority > 15U ||
        nx_io_dispatch_overlap(s, sizeof(*s), c, sizeof(*c)))
        return NX_ERROR_INVALID;
    if (s->config || !irq_free(irqs[0]) || !irq_free(irqs[1]) ||
        (RCU_AHB2EN & RCU_AHB2EN_DCIEN) || (RCU_AHB2RST & RCU_AHB2RST_DCIRST))
        return NX_ERROR_BUSY;
    if (!(RCU_AHB1EN & RCU_AHB1EN_DMA1EN) ||
        (RCU_AHB1RST & RCU_AHB1RST_DMA1RST))
        return NX_ERROR_STATE;
    if (READ(CHCTL) || READ(CHCNT) || READ(CHP) || READ(CHM0) || READ(CHM1) ||
        dma_flags() || !nx_gd_dci_direct_dma())
        return NX_ERROR_BUSY;
    s->config = c;
    s->gate = true;
    rcu_periph_clock_enable(RCU_DCI);
    nx_arch_dsb();
    if (!nx_gd_dci_domains())
        return NX_ERROR_STATE;
    if (READ(DCI_CTL) || READ(DCI_INTEN) || (READ(DCI_STAT1) & CAMERA_EVENTS) ||
        (READ(DCI_STAT0) & DCI_STAT0_FV))
        return NX_ERROR_BUSY;
    for (unsigned i = 0; i < 3; i++)
        if (!pad(s, i, true))
            return NX_ERROR_BUSY;
    for (unsigned i = 0; i < 2; i++)
        s->priorities[i] = (uint8_t)NVIC_GetPriority(irqs[i]);
    s->vectors = true;
    for (unsigned i = 0; i < 2; i++) {
        NVIC_SetPriority(irqs[i], c->priority);
        if (NVIC_GetPriority(irqs[i]) != c->priority)
            return NX_ERROR_IO;
    }
    s->format =
        (c->continuous ? (c->frame_divisor == 4U   ? 2U << 8U
                          : c->frame_divisor == 2U ? 1U << 8U
                                                   : 0U)
                       : DCI_CTL_SNAP) |
        (c->jpeg ? DCI_CTL_JM : 0U) | (c->pclk_falling ? 0U : DCI_CTL_CKS) |
        (c->hsync_high ? DCI_CTL_HPS : 0U) | (c->vsync_high ? DCI_CTL_VPS : 0U);
    s->format_owned = true;
    WRITE(DCI_CTL, s->format);
    WRITE(DCI_INTC, 31U);
    nx_arch_dsb();
    if (READ(DCI_CTL) != s->format || !nx_gd_dci_domains())
        return NX_ERROR_IO;
    s->initialized = true;
    return NX_SUCCESS;
}
typedef struct {
    const void* p;
    size_t n;
} span_t;
static bool separate(span_t a, span_t b) {
    return !nx_io_dispatch_overlap(a.p, a.n, b.p, b.n);
}
static nx_result_t validate(nx_gd_dci_t* s, const nx_capture_request_t* q,
                            size_t owner_bytes, span_t request) {
    nx_stream_t* st = q->destination;
    nx_frame_stream_t* f = q->raw_frame;
    size_t bytes = q->storage_bytes;
    if (!nx_io_dispatch_span(st, sizeof(*st), _Alignof(nx_stream_t)) ||
        ((s->config->jpeg || s->config->continuous)
             ? f != NULL
             : !nx_io_dispatch_span(f, sizeof(*f),
                                    _Alignof(nx_frame_stream_t))) ||
        !st->count || (s->config->continuous && st->count < 3U) ||
        st->count > SIZE_MAX / sizeof(*st->slots) ||
        !nx_io_dispatch_span(st->slots, st->count * sizeof(*st->slots),
                             _Alignof(nx_stream_slot_t)) ||
        s->config->region_count > SIZE_MAX / sizeof(*s->config->regions) ||
        (!s->config->continuous && q->base.deadline == NX_DEADLINE_NEVER) ||
        nx_deadline_expired(q->base.deadline, nx_time_now_us()))
        return NX_ERROR_INVALID;
    if (st->stopping || st->outstanding)
        return NX_ERROR_BUSY;
    span_t ctrl[] = {{s, owner_bytes},
                     {s->config, sizeof(*s->config)},
                     {s->config->regions,
                      s->config->region_count * sizeof(*s->config->regions)},
                     request,
                     {st, sizeof(*st)},
                     {st->slots, st->count * sizeof(*st->slots)},
                     {f, sizeof(*f)}};
    size_t control_count = sizeof(ctrl) / sizeof(ctrl[0]) - (f ? 0U : 1U);
    for (size_t i = 0; i < control_count; i++)
        for (size_t j = 0; j < i; j++)
            if (!separate(ctrl[i], ctrl[j]))
                return NX_ERROR_INVALID;
    if (s->config->continuous)
        bytes = st->slots[0].capacity;
    if (!bytes || bytes % 4U || bytes / 4U > 65535U)
        return NX_ERROR_INVALID;
    nx_frame_layout_t plan;
    if (f &&
        (f->stream != st || f->layout.plane_count != 1U ||
         f->layout.planes[0].offset || f->layout.planes[0].row_bytes % 4U ||
         f->layout.planes[0].row_bytes != f->layout.planes[0].stride ||
         f->layout.bytes != bytes ||
         nx_frame_layout_planar(f->layout.planes, 1, &plan) != NX_SUCCESS ||
         plan.bytes != bytes))
        return NX_ERROR_INVALID;
    for (size_t i = 0; i < st->count; i++) {
        nx_stream_slot_t* slot = &st->slots[i];
        if (s->config->continuous && slot->capacity != bytes)
            return NX_ERROR_INVALID;
        span_t data = {slot->data, slot->capacity};
        nx_result_t r = nx_dma_storage_validate(
            s->config->regions, s->config->region_count, slot->data,
            slot->capacity, bytes, 4, 0, NX_DMA_FROM_DEVICE);
        if (r != NX_SUCCESS)
            return r;
        if ((uintptr_t)slot->data > UINT32_MAX ||
            slot->state != NX_STREAM_SLOT_FREE)
            return NX_ERROR_INVALID;
        for (size_t j = 0; j < control_count; j++)
            if (!separate(data, ctrl[j]))
                return NX_ERROR_INVALID;
        for (size_t j = 0; j < i; j++)
            if (!separate(data,
                          (span_t){st->slots[j].data, st->slots[j].capacity}))
                return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}
static void begin_drain(nx_gd_dci_t* s, nx_result_t r) {
    if (!s->active)
        return;
    if (!s->draining) {
        s->draining = true;
        s->result = r;
        (void)nx_request_transition(&s->active->base, NX_REQUEST_DRAINING);
    } else if (s->result == NX_SUCCESS && r != NX_SUCCESS)
        s->result = r;
}
static nx_result_t held(nx_gd_dci_t* s) {
    if (s->active && nx_request_state(&s->active->base) == NX_REQUEST_DRAINING)
        (void)nx_request_transition(&s->active->base, NX_REQUEST_QUARANTINED);
    return NX_ERROR_BUSY;
}
static bool matches_dma(nx_gd_dci_t* s) {
    return nx_gd_dci_direct_dma() && READ(CHP) == DMA_ADDR &&
           READ(CHM0) == (uint32_t)(uintptr_t)s->fill.data && !READ(CHM1) &&
           (READ(CHCTL) & ~(uint32_t)DMA_CHXCTL_CHEN) == DMA_PLAN &&
           nx_gd_dci_domains();
}
bool nx_gd_dci_idle(const nx_gd_dci_t* s) {
    return nx_gd_dci_domains() && nx_gd_dci_live_pads() &&
           READ(DCI_CTL) == s->format && !READ(DCI_INTEN) &&
           !(READ(DCI_STAT1) & CAMERA_EVENTS) && !READ(CHCTL) && !READ(CHCNT) &&
           !READ(CHP) && !READ(CHM0) && !READ(CHM1) && nx_gd_dci_direct_dma() &&
           !dma_flags() && irq_free(irqs[0]) && irq_free(irqs[1]) &&
           nx_gd_dci_domains();
}
static nx_result_t arm_one(nx_gd_dci_t* s, nx_capture_request_t* q) {
    nx_result_t r;
    r = nx_stream_post_reserve(&s->posted, &s->fill);
    if (r != NX_SUCCESS)
        return r;
    r = nx_request_admit(&q->base, NX_REQUEST_ACTIVE);
    if (r != NX_SUCCESS) {
        (void)nx_stream_post_abort(&s->posted, &s->fill, false);
        return r;
    }
    s->active = q;
    s->draining = false;
    s->armed = true;
    s->produced = 0;
    s->frame_events = s->dma_events = 0;
    s->dma_phase = DMA_ARMING;
    nx_arch_irq_state_t lock = nx_arch_irq_save();
    WRITE(DCI_INTC, 31U);
    WRITE(DMA_INTC0(DMA1), DMA_FLAGS << 6U);
    if ((READ(DCI_STAT1) & CAMERA_EVENTS) || dma_flags() ||
        !nx_gd_dci_domains()) {
        begin_drain(s, NX_ERROR_IO);
        goto done;
    }
    WRITE(CHP, DMA_ADDR);
    WRITE(CHM0, (uint32_t)(uintptr_t)s->fill.data);
    WRITE(CHCNT, (uint32_t)(q->storage_bytes / 4U));
    WRITE(CHCTL, DMA_PLAN);
    if (!matches_dma(s) || READ(CHCNT) != q->storage_bytes / 4U ||
        !nx_gd_dci_domains()) {
        begin_drain(s, NX_ERROR_IO);
        goto done;
    }
    s->dma_phase = DMA_RUNNING;
    WRITE(DCI_INTEN, CAMERA_EVENTS);
    NVIC_EnableIRQ(irqs[0]);
    NVIC_EnableIRQ(irqs[1]);
    WRITE(CHCTL, DMA_PLAN | DMA_CHXCTL_CHEN);
    if (READ(DCI_INTEN) != CAMERA_EVENTS || !NVIC_GetEnableIRQ(irqs[0]) ||
        !NVIC_GetEnableIRQ(irqs[1]) || !(READ(CHCTL) & DMA_CHXCTL_CHEN) ||
        !nx_gd_dci_domains()) {
        begin_drain(s, NX_ERROR_IO);
        goto done;
    }
    WRITE(DCI_CTL, s->format | DCI_CTL_DCIEN);
    nx_arch_dsb();
    WRITE(DCI_CTL, s->format | DCI_CTL_DCIEN | DCI_CTL_CAP);
    uint32_t started = READ(DCI_CTL);
    if (!(started & DCI_CTL_DCIEN) ||
        (!(started & DCI_CTL_CAP) && !(READ(DCI_STAT1) & DCI_STAT1_EFF)) ||
        !nx_gd_dci_domains())
        begin_drain(s, NX_ERROR_IO);
done:
    nx_arch_irq_restore(lock);
    return NX_SUCCESS;
}
static nx_result_t snapshot(void* ctx, nx_capture_request_t* q) {
    nx_gd_dci_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->initialized || s->closing)
        return NX_ERROR_STATE;
    if (!nx_io_dispatch_span(q, sizeof(*q), _Alignof(nx_capture_request_t)) ||
        nx_io_dispatch_overlap(q, sizeof(*q), s, sizeof(*s)) ||
        nx_io_dispatch_overlap(q, sizeof(*q), s->config, sizeof(*s->config)))
        return NX_ERROR_INVALID;
    if (s->active)
        return NX_ERROR_BUSY;
    if (!nx_gd_dci_idle(s))
        return NX_ERROR_BUSY;
    if (nx_request_state(&q->base) != NX_REQUEST_READY)
        return NX_ERROR_BUSY;
    nx_result_t r = validate(s, q, sizeof(*s), (span_t){q, sizeof(*q)});
    if (r != NX_SUCCESS)
        return r;
    r = nx_stream_post_initialize(&s->posted, q->destination);
    if (r != NX_SUCCESS)
        return r;
    return arm_one(s, q);
}
/* A direct-mode peripheral-to-memory channel returns CHEN=0 after its last
 * AHB write. FRAME and CAP refer to the camera, independent of that write. */
static nx_result_t drain(nx_gd_dci_t* s, bool recover) {
    if (!nx_gd_dci_domains())
        return held(s);
    observe(s);
    if ((s->frame_events & (DCI_STAT1_OVRF | DCI_STAT1_ESEF)) ||
        (s->dma_events & DMA_ERRORS))
        begin_drain(s, NX_ERROR_IO);
    WRITE(DCI_INTEN, 0);
    uint32_t ctl = READ(DCI_CTL);
    if (ctl & DCI_CTL_CAP)
        WRITE(DCI_CTL, ctl & ~(uint32_t)DCI_CTL_CAP);
    if (READ(DCI_INTEN) || !nx_gd_dci_domains())
        return held(s);
    if (!lane_owned(s))
        return held(s);
    uint32_t ch = READ(CHCTL);
    if (ch & DMA_CHXCTL_CHEN)
        WRITE(CHCTL, ch & ~(uint32_t)DMA_CHXCTL_CHEN);
    nx_arch_dsb();
    for (uint32_t n = 0; n < s->config->poll_limit && nx_gd_dci_domains() &&
                         (READ(CHCTL) & DMA_CHXCTL_CHEN);
         n++) {
    }
    if (!nx_gd_dci_domains() || (READ(CHCTL) & DMA_CHXCTL_CHEN) ||
        !nx_gd_dci_domains())
        return held(s);
    if (s->dma_phase == DMA_RUNNING)
        s->dma_phase = DMA_MASKING;
    WRITE(CHCTL, 0);
    if (READ(CHCTL) || !nx_gd_dci_domains() || !nx_gd_dci_detach() ||
        !nx_gd_dci_domains())
        return held(s);
    if (recover) {
        rcu_periph_reset_enable(RCU_DCIRST);
        nx_arch_dsb();
        if (!(RCU_AHB2RST & RCU_AHB2RST_DCIRST))
            return held(s);
        rcu_periph_reset_disable(RCU_DCIRST);
        nx_arch_dsb();
        if (!nx_gd_dci_domains() || READ(DCI_CTL) || READ(DCI_INTEN) ||
            (READ(DCI_STAT0) & DCI_STAT0_FV) || !nx_gd_dci_domains())
            return held(s);
        s->initialized = false;
        s->format_owned = false;
        s->closing = true;
    } else {
        if (READ(DCI_CTL) & DCI_CTL_CAP)
            return held(s);
        if (READ(DCI_STAT0) & DCI_STAT0_FV) {
            begin_drain(s, NX_ERROR_OVERFLOW);
            for (unsigned i = 0; i < 4 && nx_gd_dci_domains() &&
                                 (READ(DCI_STAT0) & DCI_STAT0_FV);
                 i++)
                (void)READ(DCI_DATA);
        }
        if (!nx_gd_dci_domains() || (READ(DCI_STAT0) & DCI_STAT0_FV) ||
            !nx_gd_dci_domains())
            return held(s);
        WRITE(DCI_CTL, s->format);
        if (READ(DCI_CTL) != s->format || !nx_gd_dci_domains())
            return held(s);
    }
    observe(s);
    if ((s->frame_events & (DCI_STAT1_OVRF | DCI_STAT1_ESEF)) ||
        (s->dma_events & DMA_ERRORS))
        begin_drain(s, NX_ERROR_IO);
    /* UM 10.5.1: software disable may assert FTF before the original
     * allocation fills. Count the words only after CHEN and both IRQs join;
     * retain that count across any later W1C/address withdrawal retry. */
    if (s->result == NX_SUCCESS && s->dma_phase != DMA_CLEARING) {
        size_t remaining = READ(CHCNT);
        size_t capacity = s->active->storage_bytes / 4U;
        if (!nx_gd_dci_domains())
            return held(s);
        if (!(s->frame_events & DCI_STAT1_EFF) || remaining >= capacity ||
            (!remaining && !(s->dma_events & DMA_INTF_FTFIF)) ||
            (!s->config->jpeg && remaining))
            begin_drain(s, NX_ERROR_IO);
        else
            s->produced = (capacity - remaining) * 4U;
    }
    if (!lane_owned(s))
        return held(s);
    s->dma_phase = DMA_CLEARING;
    WRITE(CHM0, 0);
    WRITE(CHP, 0);
    WRITE(CHCNT, 0);
    /* A late posted error must be recorded before its W1C. Unobserved
     * events survive and the last read forces another join attempt. */
    observe(s);
    if ((s->frame_events & (DCI_STAT1_OVRF | DCI_STAT1_ESEF)) ||
        (s->dma_events & DMA_ERRORS))
        begin_drain(s, NX_ERROR_IO);
    nx_arch_dsb();
    if (READ(CHM0) || READ(CHP) || READ(CHM1) || READ(CHCNT) || READ(CHCTL) ||
        dma_flags() || (READ(DCI_STAT1) & CAMERA_EVENTS) || READ(DCI_INTEN) ||
        (READ(DCI_CTL) & (DCI_CTL_CAP | DCI_CTL_DCIEN)) ||
        (READ(DCI_STAT0) & DCI_STAT0_FV) || !irq_free(irqs[0]) ||
        !irq_free(irqs[1]) || !nx_gd_dci_domains())
        return held(s);
    nx_capture_request_t* q = s->active;
    nx_result_t final = s->result;
    nx_result_t r;
    if (final != NX_SUCCESS)
        r = nx_stream_post_abort(&s->posted, &s->fill, true);
    else if (s->config->jpeg)
        r = nx_stream_post_publish(&s->posted, &s->fill, s->produced, 0);
    else
        r = nx_frame_stream_post_publish(q->raw_frame, &s->posted, &s->fill, 0);
    if (r != NX_SUCCESS)
        return held(s);
    s->armed = false;
    s->active = NULL;
    s->draining = false;
    nx_request_settle(&q->base, final, final == NX_SUCCESS ? s->produced : 0U);
    return NX_SUCCESS;
}
static nx_result_t service(void* ctx) {
    nx_gd_dci_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config)
        return NX_ERROR_STATE;
    if (!s->active)
        return NX_SUCCESS;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (!nx_gd_dci_domains() || !nx_gd_dci_live_pads())
        begin_drain(s, NX_ERROR_IO);
    else {
        observe(s);
        if ((s->dma_events & DMA_ERRORS) ||
            (s->frame_events & (DCI_STAT1_OVRF | DCI_STAT1_ESEF)))
            begin_drain(s, NX_ERROR_IO);
        else if (!s->draining && !matches_dma(s))
            begin_drain(s, NX_ERROR_IO);
        else if ((s->frame_events & DCI_STAT1_EFF) &&
                 ((s->dma_events & DMA_INTF_FTFIF) ||
                  (s->config->jpeg && !(READ(DCI_STAT0) & DCI_STAT0_FV))) &&
                 !(READ(DCI_CTL) & DCI_CTL_CAP) && nx_gd_dci_domains())
            begin_drain(s, NX_SUCCESS);
        else if (nx_deadline_expired(s->active->base.deadline,
                                     nx_time_now_us()))
            begin_drain(s, NX_ERROR_TIMEOUT);
    }
    nx_result_t r = s->draining ? drain(s, false) : NX_SUCCESS;
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t cancel(void* ctx, nx_capture_request_t* q) {
    nx_gd_dci_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !q || q != s->active)
        return NX_ERROR_STATE;
    begin_drain(s, NX_ERROR_CANCELLED);
    return service(s);
}
static nx_result_t stop(void* ctx) {
    nx_gd_dci_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config)
        return NX_ERROR_STATE;
    if (!s->active)
        return NX_SUCCESS;
    begin_drain(s, NX_ERROR_CANCELLED);
    return service(s);
}
static nx_result_t recover(void* ctx) {
    nx_gd_dci_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->active || !s->draining)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    begin_drain(s, NX_ERROR_IO);
    nx_result_t r = drain(s, true);
    nx_arch_irq_restore(guard);
    return r;
}
nx_result_t nx_gd_dci_close(nx_gd_dci_t* s) {
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    s->closing = true;
    nx_result_t r = stop(s);
    if (r != NX_SUCCESS)
        return r;
    if (s->format_owned) {
        if (!nx_gd_dci_domains() || !irq_free(irqs[0]) || !irq_free(irqs[1]))
            return NX_ERROR_BUSY;
        WRITE(DCI_CTL, 0);
        nx_arch_dsb();
        if (READ(DCI_CTL) || READ(DCI_INTEN) || !nx_gd_dci_domains())
            return NX_ERROR_BUSY;
        s->format_owned = false;
    }
    if (s->vectors) {
        for (unsigned i = 0; i < 2; i++) {
            if (!irq_free(irqs[i]))
                return NX_ERROR_BUSY;
            NVIC_SetPriority(irqs[i], s->priorities[i]);
            if (NVIC_GetPriority(irqs[i]) != s->priorities[i])
                return NX_ERROR_BUSY;
        }
        s->vectors = false;
    }
    for (unsigned i = 3; i > 0; i--) {
        unsigned b = i - 1;
        if (s->pads[b].owned) {
            if (!pad(s, b, false))
                return NX_ERROR_BUSY;
            s->pads[b].owned = false;
        }
    }
    if (s->gate) {
        if (RCU_AHB2RST & RCU_AHB2RST_DCIRST)
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_DCI);
        nx_arch_dsb();
        if (RCU_AHB2EN & RCU_AHB2EN_DCIEN)
            return NX_ERROR_BUSY;
    }
    *s = (nx_gd_dci_t){0};
    return NX_SUCCESS;
}
const nx_capture_ops_t nx_gd_dci_ops = {.snapshot = snapshot,
                                        .service = service,
                                        .cancel = cancel,
                                        .stop = stop,
                                        .recover = recover};

/* A series posts only into free slots. An application may consume the
 * previous frame while the camera waits, with the source fully stopped. */
static nx_result_t finish_series(nx_gd_dci_frames_t* s, nx_result_t result) {
    nx_capture_frames_request_t* q = s->session;
    s->session = NULL;
    nx_request_settle(&q->base, result, s->complete);
    return NX_SUCCESS;
}
static nx_result_t series_service(void* ctx) {
    nx_gd_dci_frames_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->base.config)
        return NX_ERROR_STATE;
    nx_capture_frames_request_t* q = s->session;
    if (!q)
        return NX_SUCCESS;
    if (s->base.active) {
        nx_result_t r = service(&s->base);
        if (s->base.active) {
            if (s->base.draining && s->base.result != NX_SUCCESS) {
                if (nx_request_state(&q->base) == NX_REQUEST_ACTIVE)
                    (void)nx_request_transition(&q->base, NX_REQUEST_DRAINING);
                if (nx_request_state(&s->one.base) == NX_REQUEST_QUARANTINED &&
                    nx_request_state(&q->base) == NX_REQUEST_DRAINING)
                    (void)nx_request_transition(&q->base,
                                                NX_REQUEST_QUARANTINED);
            }
            return r;
        }
    }
    if (nx_request_state(&s->one.base) == NX_REQUEST_SETTLED) {
        nx_result_t wire;
        size_t bytes;
        if (nx_request_result(&s->one.base, &wire, &bytes) != NX_SUCCESS)
            return NX_ERROR_STATE;
        if (wire != NX_SUCCESS)
            return finish_series(s, wire);
        ++s->complete;
        if (s->complete == q->frame_count)
            return finish_series(s, NX_SUCCESS);
        nx_request_initialize(&s->one.base);
    }
    if (s->stopping)
        return finish_series(s, NX_ERROR_CANCELLED);
    if (nx_deadline_expired(q->base.deadline, nx_time_now_us()))
        return finish_series(s, NX_ERROR_TIMEOUT);
    if (!nx_gd_dci_idle(&s->base))
        return finish_series(s, NX_ERROR_STATE);
    if (!nx_stream_post_can_reserve(&s->base.posted))
        return NX_SUCCESS;
    nx_result_t r = nx_request_prepare(&s->one.base, q->base.deadline);
    if (r == NX_SUCCESS)
        r = arm_one(&s->base, &s->one);
    return r == NX_SUCCESS ? NX_SUCCESS : finish_series(s, r);
}
static nx_result_t start_series(void* ctx, nx_capture_frames_request_t* q) {
    nx_gd_dci_frames_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->base.initialized || s->base.closing)
        return NX_ERROR_STATE;
    if (!nx_io_dispatch_span(q, sizeof(*q),
                             _Alignof(nx_capture_frames_request_t)) ||
        nx_io_dispatch_overlap(q, sizeof(*q), s, sizeof(*s)) ||
        nx_io_dispatch_overlap(q, sizeof(*q), s->base.config,
                               sizeof(*s->base.config)) ||
        !q->frame_count)
        return NX_ERROR_INVALID;
    if (s->session || s->base.active ||
        nx_request_state(&q->base) != NX_REQUEST_READY ||
        !nx_gd_dci_idle(&s->base))
        return NX_ERROR_BUSY;
    nx_capture_request_t proposal = {.destination = q->destination,
                                     .raw_frame = q->raw_frame,
                                     .storage_bytes = q->storage_bytes};
    nx_request_initialize(&proposal.base);
    nx_result_t r = nx_request_prepare(&proposal.base, q->base.deadline);
    if (r == NX_SUCCESS)
        r = validate(&s->base, &proposal, sizeof(*s), (span_t){q, sizeof(*q)});
    if (r == NX_SUCCESS)
        r = nx_stream_post_initialize(&s->base.posted, q->destination);
    if (r == NX_SUCCESS)
        r = nx_request_admit(&q->base, NX_REQUEST_ACTIVE);
    if (r != NX_SUCCESS)
        return r;
    nx_request_initialize(&s->one.base);
    s->one.destination = q->destination;
    s->one.raw_frame = q->raw_frame;
    s->one.storage_bytes = q->storage_bytes;
    s->session = q;
    s->complete = 0;
    s->stopping = false;
    (void)series_service(s);
    return NX_SUCCESS;
}
static nx_result_t series_stop(void* ctx) {
    nx_gd_dci_frames_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    s->stopping = true;
    if (s->base.active)
        begin_drain(&s->base, NX_ERROR_CANCELLED);
    return s->session ? series_service(s) : NX_SUCCESS;
}
static nx_result_t series_recover(void* ctx) {
    nx_gd_dci_frames_t* s = ctx;
    if (!nx_gd_dci_task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->session)
        return NX_ERROR_STATE;
    nx_result_t r = recover(&s->base);
    return r == NX_SUCCESS ? series_service(s) : r;
}
nx_result_t nx_gd_dci_frames_prepare(nx_gd_dci_frames_t* s,
                                     const nx_gd_dci_config_t* c) {
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd_dci_frames_t)) ||
        !nx_io_dispatch_span(c, sizeof(*c), _Alignof(nx_gd_dci_config_t)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c, sizeof(*c)) ||
        !c->region_count || c->region_count > SIZE_MAX / sizeof(*c->regions) ||
        !nx_io_dispatch_span(c->regions, c->region_count * sizeof(*c->regions),
                             _Alignof(nx_dma_memory_region_t)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c->regions,
                               c->region_count * sizeof(*c->regions)))
        return NX_ERROR_INVALID;
    if (s->session)
        return NX_ERROR_BUSY;
    return nx_gd_dci_prepare(&s->base, c);
}
nx_result_t nx_gd_dci_frames_close(nx_gd_dci_frames_t* s) {
    nx_result_t r = series_stop(s);
    return r == NX_SUCCESS ? nx_gd_dci_close(&s->base) : r;
}
const nx_capture_ops_t nx_gd_dci_frames_ops = {.service = series_service,
                                               .start_frames = start_series,
                                               .recover = series_recover,
                                               .stop = series_stop};

nx_result_t nx_gd_dci_block_storage(nx_gd_dci_blocks_t* s,
                                    nx_stream_t* stream) {
    nx_capture_request_t probe = {.destination = stream};
    nx_request_initialize(&probe.base);
    return validate(&s->base, &probe, sizeof(*s), (span_t){NULL, 0});
}
