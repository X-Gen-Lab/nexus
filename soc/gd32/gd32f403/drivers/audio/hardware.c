/**
 * \file hardware.c
 * \brief GD32F403 I2S1 and DMA0 channel 4 hardware
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "hardware.h"
#include "dispatch_checks.h"
#include "system.h"
#define PADS       (GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_15)
#define PIN_FIELDS UINT32_C(0xf0ff0000)
#define PIN_MODE   UINT32_C(0xa0aa0000)
#define FORMAT     (SPI_I2SCTL_I2SSEL | I2S_MODE_MASTERTX)
#define DMA_MODE                                                               \
    ((uint32_t)(DMA_CHXCTL_DIR | DMA_CHXCTL_MNAGA | DMA_CHXCTL_CMEN |          \
                DMA_CHXCTL_HTFIE | DMA_CHXCTL_FTFIE | DMA_CHXCTL_ERRIE |       \
                DMA_PERIPHERAL_WIDTH_16BIT | DMA_MEMORY_WIDTH_16BIT))
#define DMA_CONTROL DMA_CHCTL(DMA0, DMA_CH4)
#define DMA_COUNT   DMA_CHCNT(DMA0, DMA_CH4)
#define DMA_MEMORY  DMA_CHMADDR(DMA0, DMA_CH4)
#define DMA_PORT    DMA_CHPADDR(DMA0, DMA_CH4)
#define EVENTS      ((uint32_t)(NX_AUDIO_HT | NX_AUDIO_TC | NX_AUDIO_ERR))
#define HALF        NX_GD403_AUDIO_HALFWORDS

bool nx_gd403_audio_task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool clocks(void) {
    return nx_gd403_system_ready() && !(RCU_CFG1 & RCU_CFG1_I2S1SEL) &&
           (RCU_AHBEN & RCU_AHBEN_DMA0EN) && (RCU_APB2EN & RCU_APB2EN_PBEN) &&
           (RCU_APB1EN & RCU_APB1EN_SPI1EN) &&
           !(RCU_APB1RST & RCU_APB1RST_SPI1RST) &&
           !(RCU_APB2RST & RCU_APB2RST_PBRST);
}
static bool locked(void) {
    return (GPIO_LOCK(GPIOB) & GPIO_LOCK_LKK) && (GPIO_LOCK(GPIOB) & PADS);
}
static bool irq_used(IRQn_Type n) {
    return NVIC_GetEnableIRQ(n) || NVIC_GetActive(n) || NVIC_GetPendingIRQ(n);
}
static uint32_t prescale(const nx_gd403_audio_config_t* c) {
    return c->divider | (c->odd ? (uint32_t)SPI_I2SPSC_OF : 0U);
}
uint32_t nx_gd403_audio_events(void) {
    return (DMA_INTF(DMA0) >> 16U) & EVENTS;
}
void nx_gd403_audio_ack(uint32_t flags) {
    DMA_INTC(DMA0) = (flags & EVENTS) << 16U;
    nx_arch_dsb();
}
bool nx_gd403_audio_route(const nx_gd403_audio_t* s) {
    return clocks() && !irq_used(SPI1_IRQn) &&
           (GPIO_CTL1(GPIOB) & PIN_FIELDS) == PIN_MODE &&
           SPI_I2SPSC(SPI1) == prescale(s->config) &&
           NVIC_GetPriority(DMA0_Channel4_IRQn) == s->config->priority;
}
bool nx_gd403_audio_idle(const nx_gd403_audio_t* s) {
    return nx_gd403_audio_route(s) && SPI_I2SCTL(SPI1) == FORMAT &&
           SPI_CTL1(SPI1) == 0U && DMA_CONTROL == 0 && DMA_COUNT == 0 &&
           DMA_MEMORY == 0 && DMA_PORT == 0 && nx_gd403_audio_events() == 0 &&
           !irq_used(DMA0_Channel4_IRQn) &&
           (SPI_STAT(SPI1) & (SPI_STAT_TBE | SPI_STAT_TRANS | SPI_STAT_RXORERR |
                              SPI_STAT_TXURERR)) == SPI_STAT_TBE;
}
bool nx_gd403_audio_span(const nx_gd403_audio_t* s, const void* p, size_t bytes,
                         size_t align) {
    const uintptr_t regs[] = {SPI1, DMA0, GPIOB, RCU_BASE};
    if (!nx_io_dispatch_span(p, bytes, align) ||
        nx_io_dispatch_overlap(s, sizeof(*s), p, bytes) ||
        nx_io_dispatch_overlap(s->config, sizeof(*s->config), p, bytes) ||
        nx_io_dispatch_overlap(
            s->config->regions,
            s->config->region_count * sizeof(*s->config->regions), p, bytes) ||
        nx_io_dispatch_overlap(&nx_gd403_audio_ops, sizeof(nx_gd403_audio_ops),
                               p, bytes))
        return false;
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); ++i)
        if (nx_io_dispatch_overlap((const void*)regs[i], 0x400U, p, bytes))
            return false;
    return true;
}
nx_result_t nx_gd403_audio_admit(const nx_gd403_audio_t* s,
                                 const nx_gd403_audio_config_t* c) {
    if (!s || !c || !c->regions || !c->region_count || c->region_count > 16U ||
        c->divider < 2U || c->priority > 15U || !c->rate.denominator ||
        c->rate.denominator > UINT32_MAX || !c->rate.numerator_hz ||
        c->rate.numerator_hz > UINT32_MAX)
        return NX_ERROR_INVALID;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (s->config || (RCU_APB1EN & RCU_APB1EN_SPI1EN) || irq_used(SPI1_IRQn) ||
        irq_used(DMA0_Channel4_IRQn))
        return NX_ERROR_BUSY;
    uint32_t frame = 32U * (2U * c->divider + c->odd);
    if (c->rate.numerator_hz * frame !=
            UINT64_C(8000000) * c->rate.denominator ||
        c->max_sample_rate_hz < (8168000U + frame - 1U) / frame ||
        c->max_sample_rate_hz > 40000U || !c->max_service_gap_us ||
        c->max_service_gap_us > 1000000U ||
        (2U * (uint64_t)c->max_service_gap_us + 2U) * c->max_sample_rate_hz >=
            (HALF / 2U - 1U) * UINT64_C(1000000))
        return NX_ERROR_UNSUPPORTED;
    return nx_dma_buffer_validate(c->regions, c->region_count,
                                  (const void*)(uintptr_t)s->staging,
                                  sizeof(s->staging), 2U, NX_DMA_TO_DEVICE);
}
nx_result_t nx_gd403_audio_prepare(nx_gd403_audio_t* s,
                                   const nx_gd403_audio_config_t* c) {
    nx_result_t result = nx_gd403_audio_admit(s, c);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd403_system_ready() || (RCU_CFG1 & RCU_CFG1_I2S1SEL) ||
        (RCU_APB1RST & RCU_APB1RST_SPI1RST) ||
        (RCU_APB2RST & RCU_APB2RST_PBRST))
        return NX_ERROR_BUSY;
    s->config = c;
    s->gpio_gate = !(RCU_APB2EN & RCU_APB2EN_PBEN);
    s->dma_gate = !(RCU_AHBEN & RCU_AHBEN_DMA0EN);
    s->spi_gate = true;
    rcu_periph_clock_enable(RCU_GPIOB);
    rcu_periph_clock_enable(RCU_DMA0);
    rcu_periph_clock_enable(RCU_SPI1);
    nx_arch_dsb();
    if (!clocks())
        return NX_ERROR_IO;
    if (locked() || DMA_CONTROL || DMA_COUNT || DMA_PORT || DMA_MEMORY ||
        nx_gd403_audio_events() || SPI_CTL0(SPI1) || SPI_CTL1(SPI1) ||
        SPI_I2SCTL(SPI1) || (SPI_STAT(SPI1) & SPI_STAT_TRANS)) {
        result = nx_gd403_audio_release(s);
        return result == NX_SUCCESS ? NX_ERROR_BUSY : result;
    }
    s->owns_spi = true;
    s->previous_pins = GPIO_CTL1(GPIOB) & PIN_FIELDS;
    s->pins_owned = true;
    gpio_init(GPIOB, GPIO_MODE_AF_PP, GPIO_OSPEED_2MHZ, PADS);
    s->previous_priority = NVIC_GetPriority(DMA0_Channel4_IRQn);
    s->irq_owned = true;
    NVIC_SetPriority(DMA0_Channel4_IRQn, c->priority);
    i2s_init(SPI1, I2S_MODE_MASTERTX, I2S_STD_PHILIPS, I2S_CKPL_LOW);
    SPI_I2SPSC(SPI1) = prescale(c);
    nx_arch_dsb();
    if (!nx_gd403_audio_idle(s))
        return NX_ERROR_IO;
    s->ready = true;
    return NX_SUCCESS;
}
bool nx_gd403_audio_running(const nx_gd403_audio_t* s) {
    return nx_gd403_audio_route(s) &&
           SPI_I2SCTL(SPI1) == (FORMAT | SPI_I2SCTL_I2SEN) &&
           SPI_CTL1(SPI1) == SPI_CTL1_DMATEN &&
           DMA_CONTROL == (DMA_MODE | DMA_CHXCTL_CHEN) &&
           DMA_MEMORY == (uint32_t)(uintptr_t)s->staging &&
           DMA_PORT == (uint32_t)(uintptr_t)&SPI_DATA(SPI1) &&
           NVIC_GetEnableIRQ(DMA0_Channel4_IRQn) &&
           !(SPI_STAT(SPI1) & (SPI_STAT_RXORERR | SPI_STAT_TXURERR));
}
bool nx_gd403_audio_arm(nx_gd403_audio_t* s) {
    s->armed = true;
    DMA_MEMORY = (uint32_t)(uintptr_t)s->staging;
    DMA_PORT = (uint32_t)(uintptr_t)&SPI_DATA(SPI1);
    DMA_COUNT = 2U * HALF;
    DMA_CONTROL = DMA_MODE;
    nx_arch_dsb();
    if (DMA_CONTROL != DMA_MODE || DMA_COUNT != 2U * HALF ||
        DMA_MEMORY != (uint32_t)(uintptr_t)s->staging ||
        DMA_PORT != (uint32_t)(uintptr_t)&SPI_DATA(SPI1))
        return false;
    NVIC_EnableIRQ(DMA0_Channel4_IRQn);
    dma_channel_enable(DMA0, DMA_CH4);
    SPI_CTL1(SPI1) = SPI_CTL1_DMATEN;
    nx_arch_dsb();
    i2s_enable(SPI1);
    nx_arch_dsb();
    return nx_gd403_audio_running(s);
}
void nx_gd403_audio_withdraw(void) {
    NVIC_DisableIRQ(DMA0_Channel4_IRQn);
    if (RCU_APB1EN & RCU_APB1EN_SPI1EN)
        SPI_CTL1(SPI1) = 0U;
    if (RCU_AHBEN & RCU_AHBEN_DMA0EN)
        DMA_CONTROL &= ~(uint32_t)(DMA_CHXCTL_CHEN | DMA_CHXCTL_HTFIE |
                                   DMA_CHXCTL_FTFIE | DMA_CHXCTL_ERRIE);
    nx_arch_dsb();
}
bool nx_gd403_audio_retire(nx_gd403_audio_t* s) {
    if (!s->armed)
        return true;
    nx_gd403_audio_withdraw();
    if (!clocks())
        return false;
    if (SPI_CTL1(SPI1) || (DMA_CONTROL & DMA_CHXCTL_CHEN) ||
        NVIC_GetEnableIRQ(DMA0_Channel4_IRQn))
        return false;
    /* UM §19.4: observe TBE first, then a fresh TRANS low before I2SEN=0. */
    if ((SPI_I2SCTL(SPI1) & SPI_I2SCTL_I2SEN) &&
        (!(SPI_STAT(SPI1) & SPI_STAT_TBE) || (SPI_STAT(SPI1) & SPI_STAT_TRANS)))
        return false;
    i2s_disable(SPI1);
    DMA_CONTROL = 0U;
    DMA_COUNT = 0U;
    DMA_PORT = 0U;
    DMA_MEMORY = 0U;
    nx_gd403_audio_ack(EVENTS);
    NVIC_ClearPendingIRQ(DMA0_Channel4_IRQn);
    nx_arch_dsb();
    if ((SPI_I2SCTL(SPI1) & SPI_I2SCTL_I2SEN) || DMA_CONTROL || DMA_COUNT ||
        DMA_MEMORY || DMA_PORT || nx_gd403_audio_events() ||
        NVIC_GetPendingIRQ(DMA0_Channel4_IRQn) ||
        NVIC_GetActive(DMA0_Channel4_IRQn))
        return false;
    s->armed = false;
    return true;
}
nx_result_t nx_gd403_audio_release(nx_gd403_audio_t* s) {
    s->ready = false;
    if (s->armed || s->active)
        return NX_ERROR_BUSY;
    if (s->owns_spi) {
        if (!clocks())
            return NX_ERROR_IO;
        if (irq_used(SPI1_IRQn))
            return NX_ERROR_BUSY;
        spi_i2s_deinit(SPI1);
        nx_arch_dsb();
        if (SPI_I2SCTL(SPI1) || SPI_CTL1(SPI1) || SPI_CTL0(SPI1))
            return NX_ERROR_IO;
        s->owns_spi = false;
    }
    if (s->irq_owned) {
        if (irq_used(DMA0_Channel4_IRQn))
            return NX_ERROR_BUSY;
        NVIC_SetPriority(DMA0_Channel4_IRQn, s->previous_priority);
        if (NVIC_GetPriority(DMA0_Channel4_IRQn) != s->previous_priority)
            return NX_ERROR_IO;
        s->irq_owned = false;
    }
    if (s->pins_owned) {
        if (!(RCU_APB2EN & RCU_APB2EN_PBEN))
            return NX_ERROR_IO;
        if (locked())
            return NX_ERROR_BUSY;
        GPIO_CTL1(GPIOB) = (GPIO_CTL1(GPIOB) & ~PIN_FIELDS) | s->previous_pins;
        nx_arch_dsb();
        if ((GPIO_CTL1(GPIOB) & PIN_FIELDS) != s->previous_pins)
            return NX_ERROR_IO;
        s->pins_owned = false;
    }
    /* Other active lanes retain the shared gate even after this lane retires.
     */
    if (s->dma_gate && (RCU_AHBEN & RCU_AHBEN_DMA0EN)) {
        for (uint32_t channel = 0U; channel <= (uint32_t)DMA_CH6; ++channel)
            if (channel != (uint32_t)DMA_CH4 &&
                (DMA_CHCTL(DMA0, channel) & DMA_CHXCTL_CHEN))
                return NX_ERROR_BUSY;
    }
    if (s->spi_gate)
        rcu_periph_clock_disable(RCU_SPI1);
    if (s->dma_gate)
        rcu_periph_clock_disable(RCU_DMA0);
    if (s->gpio_gate)
        rcu_periph_clock_disable(RCU_GPIOB);
    nx_arch_dsb();
    if ((s->spi_gate && (RCU_APB1EN & RCU_APB1EN_SPI1EN)) ||
        (s->dma_gate && (RCU_AHBEN & RCU_AHBEN_DMA0EN)) ||
        (s->gpio_gate && (RCU_APB2EN & RCU_APB2EN_PBEN)))
        return NX_ERROR_IO;
    *s = (nx_gd403_audio_t){0};
    return NX_SUCCESS;
}
