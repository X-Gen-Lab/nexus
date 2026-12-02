/**
 * \file finite.c
 * \brief Timer-counted ADC0 conversions with one normal-mode DMA destination
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-02
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "finite.h"
#include "dispatch_checks.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_timer.h"
#include "gd_adc_ip.h"
#include "nexus/arch/arch.h"
#ifndef NX_GD_ADC_WRITE
#define NX_GD_ADC_WRITE(reg, value) ((reg) = (value))
#endif
#define PUT(reg, value) NX_GD_ADC_WRITE(reg, value)
#define PERIPH_ADDR     (ADC0 + 0x4cU)
#define CTL             DMA_CH0CTL(DMA1)
#define CNT             DMA_CH0CNT(DMA1)
#define PERIPH          DMA_CH0PADDR(DMA1)
#define MEMORY          DMA_CH0M0ADDR(DMA1)
#define ENABLE          DMA_CHXCTL_CHEN
#define PLAN                                                                   \
    ((1U << 11) | (1U << 13) | DMA_CHXCTL_MNAGA | DMA_CHXCTL_FTFIE |           \
     DMA_CHXCTL_TAEIE | DMA_CHXCTL_SDEIE)
#define DMA_ERRORS  (DMA_INTF_SDEIF | DMA_INTF_TAEIF | DMA_INTF_FEEIF)
#define DMA_EVENTS  (DMA_ERRORS | DMA_INTF_HTFIF | DMA_INTF_FTFIF)
#define T_EVENTS    (TIMER_INTF_CH1IF | TIMER_INTF_UPIF)
#define ADC_TRIGGER (ADC_EXTTRIG_ROUTINE_T0_CH1 | (1U << 28) | ADC_CTL1_DMA)
_Static_assert(ADC_EXTTRIG_ROUTINE_T0_CH1 == (1U << 24) &&
                   DMA1_Channel0_IRQn == 56,
               "F470 trigger and packet vector");
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool domains(void) {
    return nx_gd32_system_ready() &&
           (RCU_AHB1EN & (RCU_AHB1EN_DMA1EN | RCU_AHB1EN_PCEN)) ==
               (RCU_AHB1EN_DMA1EN | RCU_AHB1EN_PCEN) &&
           !(RCU_AHB1RST & (RCU_AHB1RST_DMA1RST | RCU_AHB1RST_PCRST)) &&
           (RCU_APB2EN & (RCU_APB2EN_TIMER0EN | RCU_APB2EN_ADC0EN)) ==
               (RCU_APB2EN_TIMER0EN | RCU_APB2EN_ADC0EN) &&
           !(RCU_APB2RST & (RCU_APB2RST_ADCRST | RCU_APB2RST_TIMER0RST));
}
static bool timer_domain(void) {
    return (RCU_APB2EN & RCU_APB2EN_TIMER0EN) &&
           !(RCU_APB2RST & RCU_APB2RST_TIMER0RST);
}
static bool adc_domain(void) {
    return (RCU_APB2EN & (RCU_APB2EN_ADC0EN | RCU_APB2EN_ADC1EN |
                          RCU_APB2EN_ADC2EN)) == RCU_APB2EN_ADC0EN &&
           !(RCU_APB2RST & RCU_APB2RST_ADCRST);
}
static bool timing(const nx_gd_adc_finite_t* s) {
    return timer_domain() && !TIMER_PSC(TIMER0) &&
           TIMER_CAR(TIMER0) == s->period - 1U &&
           TIMER_CREP(TIMER0) == s->fill.capacity / 2U - 1U &&
           TIMER_CH1CV(TIMER0) == s->period / 2U && timer_domain();
}
static bool irq_free(void) {
    return !NVIC_GetEnableIRQ(DMA1_Channel0_IRQn) &&
           !NVIC_GetPendingIRQ(DMA1_Channel0_IRQn) &&
           !NVIC_GetActive(DMA1_Channel0_IRQn);
}
static bool direct(void) {
    return (DMA_CH0FCTL(DMA1) & (DMA_CHXFCTL_FEEIE | DMA_CHXFCTL_MDMEN)) == 0;
}
static bool isolated_timer(void) {
    return !TIMER_CTL1(TIMER0) && !TIMER_SMCFG(TIMER0) &&
           !TIMER_DMAINTEN(TIMER0) && !TIMER_CHCTL0(TIMER0) &&
           !TIMER_CHCTL1(TIMER0) && !TIMER_CHCTL2(TIMER0) &&
           !TIMER_CCHP(TIMER0);
}
static bool cold_lane(void) {
    return !CTL && !CNT && !PERIPH && !MEMORY && !DMA_CH0M1ADDR(DMA1) &&
           !(DMA_INTF0(DMA1) & DMA_EVENTS) && direct();
}
static bool converter(void) {
    return nx_gd_adc_pad_correct() && nx_gd_adc_clock_profile() &&
           !ADC_CTL0(ADC0) && !ADC_OVSAMPCTL(ADC0) &&
           !(ADC_RSQ0(ADC0) & ADC_RSQ0_RL) && (ADC_RSQ2(ADC0) & 31U) == 10 &&
           (ADC_SAMPT0(ADC0) & 7U) == 7U;
}
static bool lane(const nx_gd_adc_finite_t* s) {
    if (!domains())
        return false;
    uint32_t ctl = CTL & ~(uint32_t)ENABLE, memory = MEMORY, periph = PERIPH;
    bool exact = ctl == PLAN && memory == (uint32_t)(uintptr_t)s->fill.data &&
                 periph == PERIPH_ADDR;
    bool partial = (!s->armed || s->withdrawing) && !(CTL & ENABLE) &&
                   (!ctl || ctl == PLAN) &&
                   (!memory || memory == (uint32_t)(uintptr_t)s->fill.data) &&
                   (!periph || periph == PERIPH_ADDR);
    return (exact || partial) && !DMA_CH0M1ADDR(DMA1) && direct() &&
           CNT <= s->fill.capacity / 2U && domains();
}
static void observe(nx_gd_adc_finite_t* s) {
    if (!s->programmed)
        return;
    if (!lane(s)) {
        s->result = NX_ERROR_IO;
        return;
    }
    uint32_t f = DMA_INTF0(DMA1) & DMA_EVENTS;
    uint32_t adc = ADC_STAT(ADC0);
    if (!domains()) {
        s->result = NX_ERROR_IO;
        return;
    }
    if ((f & DMA_ERRORS) || (adc & ADC_STAT_ROVF))
        s->result = NX_ERROR_IO;
    s->events |= f;
    if (f)
        PUT(DMA_INTC0(DMA1), f);
}
void nx_gd_adc_finite_irq(nx_gd_adc_finite_t* s) {
    if (!s || !s->irq)
        return;
    /* One bounded observation. A level source with lost identity must not
     * storm. */
    NVIC_DisableIRQ(DMA1_Channel0_IRQn);
    observe(s);
}
static bool separate(const void* a, size_t n, const void* b, size_t m) {
    return !nx_io_dispatch_overlap(a, n, b, m);
}
static nx_result_t slots(nx_gd_adc_finite_t* s, nx_stream_t* st) {
    if (!nx_io_dispatch_span(st, sizeof(*st), _Alignof(nx_stream_t)) ||
        !st->count || st->count > SIZE_MAX / sizeof(*st->slots) ||
        !nx_io_dispatch_span(st->slots, st->count * sizeof(*st->slots),
                             _Alignof(nx_stream_slot_t)) ||
        st->producer >= st->count || st->consumer >= st->count)
        return NX_ERROR_INVALID;
    if (st->stopping || st->outstanding)
        return NX_ERROR_BUSY;
    const void* meta[] = {s, s->config, s->config->regions, st, st->slots};
    size_t sizes[] = {sizeof(*s), sizeof(*s->config),
                      s->config->region_count * sizeof(*s->config->regions),
                      sizeof(*st), st->count * sizeof(*st->slots)};
    for (unsigned i = 0; i < 5; i++)
        for (unsigned j = 0; j < i; j++)
            if (!separate(meta[i], sizes[i], meta[j], sizes[j]))
                return NX_ERROR_INVALID;
    for (size_t i = 0; i < st->count; i++) {
        const nx_stream_slot_t* slot = &st->slots[i];
        if (!slot->capacity || slot->capacity > 512 || slot->capacity % 2U ||
            slot->state != NX_STREAM_SLOT_FREE)
            return NX_ERROR_INVALID;
        nx_result_t r = nx_dma_buffer_validate(
            s->config->regions, s->config->region_count, slot->data,
            slot->capacity, 2, NX_DMA_FROM_DEVICE);
        if (r != NX_SUCCESS)
            return r;
        if ((uintptr_t)slot->data > UINT32_MAX ||
            slot->capacity - 1U > UINT32_MAX - (uintptr_t)slot->data)
            return NX_ERROR_INVALID;
        for (unsigned j = 0; j < 5; j++)
            if (!separate(slot->data, slot->capacity, meta[j], sizes[j]))
                return NX_ERROR_INVALID;
        for (size_t j = 0; j < i; j++)
            if (!separate(slot->data, slot->capacity, st->slots[j].data,
                          st->slots[j].capacity))
                return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}
nx_result_t nx_gd_adc_finite_prepare(nx_gd_adc_finite_t* s,
                                     const nx_gd_adc_finite_config_t* c) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd_adc_finite_t)) ||
        !nx_io_dispatch_span(c, sizeof(*c),
                             _Alignof(nx_gd_adc_finite_config_t)) ||
        !c->regions || !c->region_count || c->region_count > 16 ||
        c->priority > 15 || !separate(s, sizeof(*s), c, sizeof(*c)) ||
        !nx_io_dispatch_span(c->regions, c->region_count * sizeof(*c->regions),
                             _Alignof(nx_dma_memory_region_t)) ||
        !separate(s, sizeof(*s), c->regions,
                  c->region_count * sizeof(*c->regions)))
        return NX_ERROR_INVALID;
    if (s->config || !irq_free() || (RCU_APB2EN & RCU_APB2EN_TIMER0EN) ||
        (RCU_APB2RST & (RCU_APB2RST_TIMER0RST | RCU_APB2RST_ADCRST)) ||
        !(RCU_AHB1EN & RCU_AHB1EN_DMA1EN) ||
        (RCU_AHB1RST & (RCU_AHB1RST_DMA1RST | RCU_AHB1RST_PCRST)) ||
        !cold_lane())
        return NX_ERROR_BUSY;
    s->config = c;
    nx_result_t r = nx_gd_adc_prepare(&s->adc);
    if (r != NX_SUCCESS)
        return r;
    s->timer_gate = true;
    rcu_periph_clock_enable(RCU_TIMER0);
    nx_arch_dsb();
    if (!domains() || !isolated_timer() || TIMER_CTL0(TIMER0) ||
        TIMER_INTF(TIMER0) || TIMER_PSC(TIMER0) || TIMER_CNT(TIMER0) ||
        TIMER_CREP(TIMER0) || TIMER_CH1CV(TIMER0))
        return NX_ERROR_BUSY;
    s->original_car = TIMER_CAR(TIMER0);
    s->timer_owned = true;
    s->old_priority = (uint8_t)NVIC_GetPriority(DMA1_Channel0_IRQn);
    s->priority = true;
    NVIC_SetPriority(DMA1_Channel0_IRQn, c->priority);
    return NVIC_GetPriority(DMA1_Channel0_IRQn) == c->priority ? NX_SUCCESS
                                                               : NX_ERROR_IO;
}
static nx_result_t arm(nx_gd_adc_finite_t* s) {
    if (!domains() || !converter() || !isolated_timer() || !cold_lane() ||
        !irq_free() || TIMER_CTL0(TIMER0) || ADC_CTL1(ADC0) != ADC_CTL1_ADCON ||
        (ADC_STAT(ADC0) & GD_ADC_FLAGS))
        return NX_ERROR_IO;
    if (!nx_stream_can_reserve(s->stream))
        return NX_ERROR_BUSY;
    nx_result_t r = nx_stream_reserve(s->stream, &s->fill);
    if (r != NX_SUCCESS)
        return r;
    s->programmed = true;
    s->result = NX_SUCCESS;
    s->events = 0;
    uint32_t n = (uint32_t)(s->fill.capacity / 2U);
    if (nx_deadline_finite_after(nx_time_now_us(),
                                 2000U + ((uint64_t)n * s->period + 15U) / 16U,
                                 &s->deadline) != NX_SUCCESS) {
        s->result = NX_ERROR_EXHAUSTED;
        return NX_SUCCESS;
    }
    PUT(TIMER_CTL0(TIMER0), TIMER_CTL0_SPM);
    PUT(TIMER_PSC(TIMER0), 0);
    PUT(TIMER_CAR(TIMER0), s->period - 1U);
    PUT(TIMER_CREP(TIMER0), n - 1U);
    PUT(TIMER_CH1CV(TIMER0), s->period / 2U);
    PUT(TIMER_SWEVG(TIMER0), TIMER_SWEVG_UPG);
    /* UPG transfers the repetition reload before the ADC sees any trigger. */
    PUT(TIMER_INTF(TIMER0), 0);
    PUT(PERIPH, PERIPH_ADDR);
    PUT(MEMORY, (uint32_t)(uintptr_t)s->fill.data);
    PUT(CNT, n);
    PUT(CTL, PLAN);
    nx_arch_dsb();
    if (!lane(s) || PERIPH != PERIPH_ADDR ||
        MEMORY != (uint32_t)(uintptr_t)s->fill.data || CNT != n ||
        CTL != PLAN || TIMER_CTL0(TIMER0) != TIMER_CTL0_SPM ||
        TIMER_CREP(TIMER0) != n - 1U || TIMER_CAR(TIMER0) != s->period - 1U ||
        TIMER_CH1CV(TIMER0) != s->period / 2U || TIMER_CNT(TIMER0) ||
        TIMER_INTF(TIMER0) || !domains())
        goto failed;
    s->armed = true;
    s->irq = true;
    NVIC_EnableIRQ(DMA1_Channel0_IRQn);
    PUT(CTL, PLAN | ENABLE);
    nx_arch_dsb();
    if (CTL != (PLAN | ENABLE) || !NVIC_GetEnableIRQ(DMA1_Channel0_IRQn) ||
        !domains())
        goto failed;
    PUT(ADC_CTL1(ADC0), ADC_CTL1_ADCON | ADC_TRIGGER);
    nx_arch_dsb();
    if (ADC_CTL1(ADC0) != (ADC_CTL1_ADCON | ADC_TRIGGER) || !domains())
        goto failed;
    PUT(TIMER_CTL0(TIMER0), TIMER_CTL0_SPM | TIMER_CTL0_CEN);
    nx_arch_dsb();
    if (!(TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) &&
        !(TIMER_INTF(TIMER0) & TIMER_INTF_UPIF))
        goto failed;
    if (!domains())
        goto failed;
    return NX_SUCCESS;
failed:
    s->result = NX_ERROR_IO;
    return NX_SUCCESS; /* Caller storage is now borrowed. Service reports the
                          error. */
}
static bool detach_adc(nx_gd_adc_finite_t* s, bool reset) {
    if (!adc_domain())
        return false;
    uint32_t ctl = ADC_CTL1(ADC0);
    if (ctl && ctl != ADC_CTL1_ADCON &&
        (ctl & ~(uint32_t)ADC_CTL1_DMA) !=
            (ADC_CTL1_ADCON | (ADC_TRIGGER & ~(uint32_t)ADC_CTL1_DMA)))
        return false;
    /* UM 14.4.10: withdraw DMA requests before switching the ADC off. */
    if (ctl) {
        PUT(ADC_CTL1(ADC0), ADC_CTL1_ADCON);
        nx_arch_dsb();
        if (!adc_domain() || ADC_CTL1(ADC0) != ADC_CTL1_ADCON)
            return false;
    }
    if (reset) {
        PUT(ADC_CTL1(ADC0), 0);
        nx_arch_dsb();
        if (!adc_domain() || ADC_CTL1(ADC0))
            return false;
        s->adc.calibrated = false;
        s->adc.converter = false;
    }
    return adc_domain();
}
/* TIMER0 and ADC0 can still be silenced if an unrelated DMA clock or
 * selector is lost. Never acknowledge the substituted channel's flags. */
static void quiet_sources(nx_gd_adc_finite_t* s) {
    if (timer_domain() && (!s->armed || timing(s)) && isolated_timer()) {
        uint32_t ctl = TIMER_CTL0(TIMER0);
        if (!(ctl & ~(uint32_t)(TIMER_CTL0_SPM | TIMER_CTL0_CEN)))
            PUT(TIMER_CTL0(TIMER0), 0);
    }
    (void)detach_adc(s, true);
}
static nx_result_t drain(nx_gd_adc_finite_t* s) {
    if (!domains() || !lane(s) || (s->armed && !timing(s))) {
        s->result = NX_ERROR_IO;
        quiet_sources(s);
        return NX_ERROR_BUSY;
    }
    if (!converter())
        s->result = NX_ERROR_IO;
    observe(s);
    if (!s->withdrawing) {
        uint32_t timer = TIMER_CTL0(TIMER0);
        if (!isolated_timer() ||
            (timer & ~(uint32_t)(TIMER_CTL0_SPM | TIMER_CTL0_CEN)))
            return NX_ERROR_BUSY;
        bool full = (s->events & DMA_INTF_FTFIF) && !CNT && !(CTL & ENABLE);
        bool done = !(timer & TIMER_CTL0_CEN) &&
                    (TIMER_INTF(TIMER0) & T_EVENTS) == T_EVENTS;
        if (!s->stopping && s->result == NX_SUCCESS && !(full && done)) {
            if (nx_time_now_us() < s->deadline)
                return NX_ERROR_BUSY;
            s->result = NX_ERROR_IO;
        }
        if (!domains())
            return NX_ERROR_BUSY;
        PUT(TIMER_CTL0(TIMER0), 0);
        nx_arch_dsb();
        if (!domains() || TIMER_CTL0(TIMER0))
            return NX_ERROR_BUSY;
        bool interrupted = s->stopping || s->result != NX_SUCCESS;
        if (!detach_adc(s, interrupted))
            return NX_ERROR_BUSY;
        if (!lane(s))
            return NX_ERROR_BUSY;
        PUT(CTL, CTL & ~(uint32_t)ENABLE);
        nx_arch_dsb();
        if (!domains() || (CTL & ENABLE) || !lane(s))
            return NX_ERROR_BUSY;
        if (!interrupted && CNT)
            s->result = NX_ERROR_IO;
        if (s->irq) {
            NVIC_DisableIRQ(DMA1_Channel0_IRQn);
            NVIC_ClearPendingIRQ(DMA1_Channel0_IRQn);
            nx_arch_dsb();
            if (!irq_free())
                return NX_ERROR_BUSY;
            s->irq = false;
        }
        s->withdrawing = true;
    }
    /* Check separately after each retriable ownership transition. Once the
     * gate and lane match, acknowledge only observed events, including late
     * errors. */
    if (!lane(s) || (CTL & ENABLE) || !irq_free())
        return NX_ERROR_BUSY;
    observe(s);
    if (!domains() || !lane(s) || (CTL & ENABLE))
        return NX_ERROR_BUSY;
    PUT(CTL, 0);
    PUT(MEMORY, 0);
    PUT(PERIPH, 0);
    PUT(CNT, 0);
    PUT(TIMER_INTF(TIMER0), 0);
    nx_arch_dsb();
    if (!domains() || CTL || MEMORY || PERIPH || CNT || DMA_CH0M1ADDR(DMA1) ||
        !direct())
        return NX_ERROR_BUSY;
    observe(s);
    uint32_t af = ADC_STAT(ADC0) & GD_ADC_FLAGS;
    if (af & ADC_STAT_ROVF)
        s->result = NX_ERROR_IO;
    if ((s->stopping || s->result != NX_SUCCESS) && !detach_adc(s, true))
        return NX_ERROR_BUSY;
    if (af)
        PUT(ADC_STAT(ADC0),
            (uint32_t)(ADC_STAT_WDE | ADC_STAT_EOC | ADC_STAT_EOIC |
                       ADC_STAT_STIC | ADC_STAT_STRC | ADC_STAT_ROVF) &
                ~af);
    nx_arch_dsb();
    if (!domains() || !cold_lane() || (ADC_STAT(ADC0) & GD_ADC_FLAGS) ||
        TIMER_CTL0(TIMER0) || TIMER_INTF(TIMER0) ||
        (ADC_CTL1(ADC0) & ADC_TRIGGER) || !irq_free() || !domains())
        return NX_ERROR_BUSY;
    if (!converter() || (s->armed && !timing(s)))
        s->result = NX_ERROR_IO;
    if (s->result != NX_SUCCESS && !detach_adc(s, true))
        return NX_ERROR_BUSY;
    if (!domains())
        return NX_ERROR_BUSY;
    nx_result_t r =
        s->stopping || s->result != NX_SUCCESS
            ? nx_stream_abort(s->stream, &s->fill, true)
            : nx_stream_publish(s->stream, &s->fill, s->fill.capacity,
                                NX_STREAM_BOUNDARY_TRIGGER);
    if (r != NX_SUCCESS)
        return NX_ERROR_BUSY;
    s->fill = (nx_stream_fill_t){0};
    s->programmed = s->armed = s->withdrawing = false;
    return s->result;
}
static nx_result_t service(void* ctx) {
    nx_gd_adc_finite_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->stream || s->stopping)
        return NX_ERROR_STATE;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t r = s->programmed             ? drain(s)
                    : s->result != NX_SUCCESS ? s->result
                                              : arm(s);
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t start(void* ctx, nx_stream_t* st, uint32_t hz) {
    nx_gd_adc_finite_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config || !s->adc.open || !s->timer_owned)
        return NX_ERROR_STATE;
    if (s->stream)
        return NX_ERROR_BUSY;
    if (!hz || 16000000U % hz || 16000000U / hz > 65536U ||
        16000000U / hz < 1000U)
        return NX_ERROR_INVALID;
    nx_result_t r = slots(s, st);
    if (r != NX_SUCCESS)
        return r;
    if (!s->adc.calibrated) {
        if (!domains() || ADC_CTL1(ADC0))
            return NX_ERROR_STATE;
        r = nx_gd_adc_recalibrate(&s->adc);
        if (r != NX_SUCCESS)
            return r;
    }
    s->period = 16000000U / hz;
    s->stream = st;
    s->stopping = false;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    r = arm(s);
    if (r != NX_SUCCESS)
        s->stream = NULL;
    nx_arch_irq_restore(guard);
    return r;
}
static nx_result_t stop(void* ctx) {
    nx_gd_adc_finite_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->stream)
        return NX_SUCCESS;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    s->stopping = true;
    if (s->programmed)
        (void)drain(s);
    nx_result_t r = s->programmed ? NX_ERROR_BUSY : nx_stream_stop(s->stream);
    if (r == NX_SUCCESS) {
        s->stream = NULL;
        s->stopping = false;
        s->result = NX_SUCCESS;
    }
    nx_arch_irq_restore(guard);
    return r;
}
nx_result_t nx_gd_adc_finite_close(nx_gd_adc_finite_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    if (stop(s) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    if (s->priority) {
        if (!irq_free())
            return NX_ERROR_BUSY;
        NVIC_SetPriority(DMA1_Channel0_IRQn, s->old_priority);
        if (NVIC_GetPriority(DMA1_Channel0_IRQn) != s->old_priority)
            return NX_ERROR_BUSY;
        s->priority = false;
    }
    if (s->timer_owned) {
        if (!domains() || !isolated_timer() || !cold_lane() ||
            TIMER_CTL0(TIMER0))
            return NX_ERROR_BUSY;
        PUT(TIMER_CH1CV(TIMER0), 0);
        PUT(TIMER_CREP(TIMER0), 0);
        PUT(TIMER_CAR(TIMER0), s->original_car);
        PUT(TIMER_SWEVG(TIMER0), TIMER_SWEVG_UPG);
        PUT(TIMER_INTF(TIMER0), 0);
        nx_arch_dsb();
        if (!domains() || TIMER_CREP(TIMER0) || TIMER_CH1CV(TIMER0) ||
            TIMER_CNT(TIMER0) || TIMER_INTF(TIMER0) ||
            TIMER_CAR(TIMER0) != s->original_car || !domains())
            return NX_ERROR_BUSY;
        s->timer_owned = false;
    }
    if (s->timer_gate) {
        if (RCU_APB2RST & RCU_APB2RST_TIMER0RST)
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_TIMER0);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_TIMER0EN)
            return NX_ERROR_BUSY;
        s->timer_gate = false;
    }
    nx_result_t r = nx_gd_adc_close(&s->adc);
    if (r == NX_SUCCESS)
        *s = (nx_gd_adc_finite_t){0};
    return r;
}
static bool available(const nx_gd_adc_finite_t* s, const void* out,
                      size_t size) {
    if (!s || !s->config || !separate(s, sizeof(*s), out, size) ||
        !separate(s->config, sizeof(*s->config), out, size) ||
        !separate(s->config->regions,
                  s->config->region_count * sizeof(*s->config->regions), out,
                  size))
        return false;
    const nx_stream_t* st = s->stream;
    if (!st)
        return true;
    if (!separate(st, sizeof(*st), out, size) ||
        !separate(st->slots, st->count * sizeof(*st->slots), out, size))
        return false;
    for (size_t i = 0; i < st->count; i++)
        if (!separate(st->slots[i].data, st->slots[i].capacity, out, size))
            return false;
    return true;
}
static nx_result_t info(const void* ctx, nx_adc_info_t* out) {
    const nx_gd_adc_finite_t* s = ctx;
    if (!available(s, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    return nx_gd_adc_ops.info(&s->adc, out);
}
static nx_result_t sequence(const void* ctx, nx_adc_sequence_info_t* out) {
    const nx_gd_adc_finite_t* s = ctx;
    if (!available(s, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    return nx_gd_adc_ops.sequence_info(&s->adc, out);
}
const nx_adc_ops_t nx_gd_adc_finite_ops = {.info = info,
                                           .sequence_info = sequence,
                                           .stream_start = start,
                                           .stream_service = service,
                                           .stream_stop = stop};
