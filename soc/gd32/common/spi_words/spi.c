/**
 * \file spi.c
 * \brief GD32 SPI0/1 synchronous 8/16-bit master and GPIO chip select.
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "gd_spi.h"
#include "gd_spi_core_ops.h"
#include "gd_spi_device.h"
#include "nexus/arch/arch.h"
#define ERRORS                                                                 \
    (SPI_STAT_CONFERR | SPI_STAT_RXORERR | SPI_STAT_FERR | SPI_STAT_CRCERR)
#define IDLE (SPI_STAT_TBE | SPI_STAT_TRANS)
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool gate_on(uint32_t spi) {
    return spi == SPI0 ? (RCU_APB2EN & RCU_APB2EN_SPI0EN) != 0U
                       : (RCU_APB1EN & RCU_APB1EN_SPI1EN) != 0U;
}
static bool in_reset(uint32_t spi) {
    return spi == SPI0 ? (RCU_APB2RST & RCU_APB2RST_SPI0RST) != 0U
                       : (RCU_APB1RST & RCU_APB1RST_SPI1RST) != 0U;
}
static bool cold(uint32_t spi) {
    return SPI_CTL0(spi) == 0U && SPI_CTL1(spi) == 0U &&
           (spi != SPI1 || !(SPI_I2SCTL(spi) & SPI_I2SCTL_I2SSEL)) &&
           gd_spi_normal_lines(spi) &&
           (SPI_STAT(spi) & (IDLE | SPI_STAT_RBNE | ERRORS)) == SPI_STAT_TBE;
}
static bool reset(nx_gd32_spi_t* p) {
    uint32_t spi = p->config->registers;
    if (!nx_gd_spi_bank(p->config) || !gate_on(spi) ||
        (in_reset(spi) && !p->resetting))
        return false;
    rcu_periph_reset_enum line = spi == SPI0 ? RCU_SPI0RST : RCU_SPI1RST;
    rcu_periph_reset_enable(line);
    nx_arch_dsb();
    if (!in_reset(spi))
        return false;
    p->resetting = true;
    rcu_periph_reset_disable(line);
    nx_arch_dsb();
    if (in_reset(spi))
        return false;
    p->resetting = false;
    return cold(spi);
}
bool nx_gd_spi_cs(const nx_gd32_spi_config_t* c, bool high) {
    uint32_t bit = UINT32_C(1) << c->cs;
    GPIO_BOP(c->gpio) = high ? bit : bit << 16U;
    nx_arch_dsb();
    return ((GPIO_OCTL(c->gpio) & bit) != 0U) == high;
}
nx_result_t nx_gd32_spi_admit(nx_gd32_spi_t* p, const nx_gd32_spi_config_t* c) {
    if (!p || !c || c->clock_hz != GD_SPI_CLOCK_HZ ||
        !((c->registers == SPI0 && c->gpio == GPIOA && c->cs == 4U) ||
          (c->registers == SPI1 && c->gpio == GPIOB && c->cs == 12U)) ||
        c->sck != c->cs + 1U || c->miso != c->cs + 2U || c->mosi != c->cs + 3U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    IRQn_Type irq = c->registers == SPI0 ? SPI0_IRQn : SPI1_IRQn;
    if (p->config || gate_on(c->registers) || in_reset(c->registers) ||
        NVIC_GetEnableIRQ(irq) || NVIC_GetPendingIRQ(irq) ||
        NVIC_GetActive(irq))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_spi_prepare(nx_gd32_spi_t* p,
                                const nx_gd32_spi_config_t* c) {
    nx_result_t r = nx_gd32_spi_admit(p, c);
    if (r != NX_SUCCESS)
        return r;
    if (!nx_gd_spi_bank(c))
        return NX_ERROR_STATE;
    if (!nx_gd_spi_pads_available(c))
        return NX_ERROR_BUSY;
    p->config = c;
    rcu_periph_clock_enable(c->registers == SPI0 ? RCU_SPI0 : RCU_SPI1);
    nx_arch_dsb();
    if (!gate_on(c->registers))
        return NX_ERROR_IO;
    p->gate = true;
    if (!reset(p) || !nx_gd_spi_pads_install(p))
        return NX_ERROR_IO;
    p->ready = true;
    return NX_SUCCESS;
}
static bool quiesce(nx_gd32_spi_t* p) {
    return nx_gd_spi_pads_current(p) && reset(p) &&
           nx_gd_spi_cs(p->config, true);
}
nx_result_t nx_gd_spi_core_recover(void* c) {
    nx_gd32_spi_t* p = c;
    if (!p || !p->ready)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (p->active)
        return NX_ERROR_BUSY;
    p->fault = true;
    if (!quiesce(p))
        return NX_ERROR_IO;
    p->fault = false;
    return NX_SUCCESS;
}
nx_result_t nx_gd32_spi_close(nx_gd32_spi_t* p) {
    if (!p)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p->config)
        return NX_SUCCESS;
    if (p->active)
        return NX_ERROR_BUSY;
    uint32_t spi = p->config->registers;
    if (p->resetting && !reset(p))
        return NX_ERROR_IO;
    if (p->pins_owned) {
        if (!nx_gd_spi_bank(p->config) || !gate_on(spi) || in_reset(spi))
            return NX_ERROR_IO;
        if (p->ready && !nx_gd_spi_pads_current(p))
            return NX_ERROR_BUSY;
        if ((!cold(spi) || p->fault ||
             !(GPIO_OCTL(p->config->gpio) & (1U << p->config->cs))) &&
            p->ready && !quiesce(p))
            return NX_ERROR_IO;
        p->ready = false;
        if (!nx_gd_spi_pads_restore(p))
            return NX_ERROR_IO;
        p->pins_owned = false;
    }
    if (p->gate) {
        if (!reset(p))
            return NX_ERROR_IO;
        rcu_periph_clock_disable(spi == SPI0 ? RCU_SPI0 : RCU_SPI1);
        nx_arch_dsb();
        if (gate_on(spi))
            return NX_ERROR_IO;
    }
    *p = (nx_gd32_spi_t){0};
    return NX_SUCCESS;
}
static bool safe(const nx_gd32_spi_endpoint_t* e, const void* object,
                 size_t size) {
    const nx_gd32_spi_t* p = e->port;
    return !nx_io_dispatch_overlap(object, size, e, sizeof(*e)) &&
           !nx_io_dispatch_overlap(object, size, p, sizeof(*p)) &&
           !nx_io_dispatch_overlap(object, size, p->config,
                                   sizeof(*p->config)) &&
           /* ARMv7-M peripheral and private peripheral bus address spaces. */
           !nx_io_dispatch_overlap(object, size,
                                   (void*)(uintptr_t)UINT32_C(0x40000000),
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(object, size,
                                   (void*)(uintptr_t)UINT32_C(0xe0000000),
                                   UINT32_C(0x100000));
}
static nx_result_t wait_flags(nx_gd32_spi_t* p, uint32_t mask, uint32_t value,
                              nx_time_us_t deadline) {
    const uint32_t spi = p->config->registers;
    for (unsigned poll = 0; poll < 65536U; ++poll) {
        if (!gate_on(spi) || in_reset(spi) || (SPI_STAT(spi) & ERRORS))
            return NX_ERROR_IO;
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        if ((SPI_STAT(spi) & mask) == value)
            return NX_SUCCESS;
    }
    return NX_ERROR_IO;
}
static bool selected(nx_gd32_spi_t* p, uint32_t control) {
    const nx_gd32_spi_config_t* c = p->config;
    return nx_gd_spi_bank(c) && nx_gd_spi_pads_current(p) &&
           !(GPIO_OCTL(c->gpio) & (UINT32_C(1) << c->cs)) &&
           SPI_CTL0(c->registers) == control && !SPI_CTL1(c->registers) &&
           gd_spi_normal_lines(c->registers);
}
static nx_result_t exchange(nx_gd32_spi_t* p, const nx_spi_segment_t* segments,
                            size_t count, uint8_t bits, uint32_t control,
                            nx_time_us_t deadline, size_t* done) {
    const uint32_t spi = p->config->registers;
    for (size_t phase = 0; phase < count; ++phase) {
        const nx_spi_segment_t* s = &segments[phase];
        for (size_t i = 0; i < s->words; ++i) {
            nx_result_t r =
                wait_flags(p, IDLE | SPI_STAT_RBNE, SPI_STAT_TBE, deadline);
            if (r != NX_SUCCESS)
                return r;
            if (!selected(p, control))
                return NX_ERROR_IO;
            uint16_t tx = s->dummy;
            if (s->tx)
                tx = bits == 16U ? ((const uint16_t*)s->tx)[i]
                                 : ((const uint8_t*)s->tx)[i];
            spi_i2s_data_transmit(spi, tx);
            r = wait_flags(p, SPI_STAT_RBNE, SPI_STAT_RBNE, deadline);
            if (r != NX_SUCCESS)
                return r;
            const uint16_t rx = spi_i2s_data_receive(spi);
            r = wait_flags(p, IDLE, SPI_STAT_TBE, deadline);
            if (r != NX_SUCCESS)
                return r;
            if (!selected(p, control))
                return NX_ERROR_IO;
            if (s->rx) {
                if (bits == 16U)
                    ((uint16_t*)s->rx)[i] = rx;
                else
                    ((uint8_t*)s->rx)[i] = (uint8_t)rx;
            }
            ++*done;
        }
    }
    return NX_SUCCESS;
}
static nx_result_t run(void* context, const nx_spi_segment_t* s, size_t count,
                       uint8_t bits, nx_time_us_t deadline, size_t* done,
                       size_t remain) {
    const nx_gd32_spi_endpoint_t* e = context;
    if (!e || !e->port || !done || !s || !count ||
        (bits != 8U && bits != 16U) || deadline == NX_DEADLINE_NEVER ||
        e->mode > 3U || !e->max_hz)
        return NX_ERROR_INVALID;
    nx_gd32_spi_t* p = e->port;
    if (!p->ready || p->fault || !p->config)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    const nx_gd32_spi_config_t* c = p->config;
    if (e->cs_gpio != c->gpio || e->cs_pin != c->cs ||
        !safe(e, s, count * sizeof(*s)) || !safe(e, done, sizeof(*done)))
        return NX_ERROR_INVALID;
    for (size_t i = 0; i < count; ++i) {
        if (s[i].words > remain)
            return NX_ERROR_UNSUPPORTED;
        const size_t size = s[i].words * (bits / 8U);
        if ((s[i].tx && !safe(e, s[i].tx, size)) ||
            (s[i].rx && !safe(e, s[i].rx, size)))
            return NX_ERROR_INVALID;
        remain -= s[i].words;
    }
    unsigned div = 0;
    while (div < 7U && (c->clock_hz >> (div + 1U)) > e->max_hz)
        ++div;
    if ((c->clock_hz >> (div + 1U)) > e->max_hz)
        return NX_ERROR_UNSUPPORTED;
    if (p->active)
        return NX_ERROR_BUSY;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    const uint32_t spi = c->registers;
    if (!nx_gd_spi_bank(c) || !gate_on(spi) || in_reset(spi) || !cold(spi) ||
        !nx_gd_spi_pads_current(p) ||
        !(GPIO_OCTL(c->gpio) & (UINT32_C(1) << c->cs)))
        return NX_ERROR_STATE;
    p->active = true;
    *done = 0U;
    const uint32_t control = (uint32_t)(SPI_CTL0_MSTMOD | SPI_CTL0_SWNSSEN |
                                        SPI_CTL0_SWNSS | SPI_CTL0_SPIEN) |
                             (div << 3U) | e->mode |
                             (e->lsb_first ? (uint32_t)SPI_CTL0_LF : 0U) |
                             (bits == 16U ? (uint32_t)SPI_CTL0_FF16 : 0U);
    SPI_CTL0(spi) = control;
    nx_arch_dsb();
    nx_result_t r = SPI_CTL0(spi) == control && nx_gd_spi_cs(c, false)
                        ? exchange(p, s, count, bits, control, deadline, done)
                        : NX_ERROR_IO;
    if (r == NX_SUCCESS) {
        if (!nx_gd_spi_cs(c, true))
            r = NX_ERROR_IO;
        else {
            SPI_CTL0(spi) = 0U;
            nx_arch_dsb();
            if (!cold(spi))
                r = NX_ERROR_IO;
            else if (nx_deadline_expired(deadline, nx_time_now_us()))
                r = NX_ERROR_TIMEOUT;
        }
    }
    if (r != NX_SUCCESS) {
        p->fault = true;
        if (!quiesce(p))
            r = NX_ERROR_IO;
    }
    p->active = false;
    return r;
}
static nx_result_t transfer(void* context, const nx_spi_segment_t* phases,
                            size_t count, uint8_t bits, nx_time_us_t deadline,
                            size_t* done) {
    return run(context, phases, count, bits, deadline, done, 256U);
}
nx_result_t nx_gd_spi_core_bytes(void* c, const uint8_t* tx, uint8_t* rx,
                                 size_t n, nx_time_us_t deadline,
                                 size_t* done) {
    if (!n || (!tx && !rx) ||
        !nx_io_dispatch_span(done, sizeof(*done), _Alignof(size_t)) ||
        (tx && (!nx_io_dispatch_span(tx, n, 1U) ||
                nx_io_dispatch_overlap(tx, n, done, sizeof(*done)))) ||
        (rx && (!nx_io_dispatch_span(rx, n, 1U) ||
                nx_io_dispatch_overlap(rx, n, done, sizeof(*done)))) ||
        (tx && rx && tx != rx && nx_io_dispatch_overlap(tx, n, rx, n)))
        return NX_ERROR_INVALID;
    const nx_spi_segment_t s = {tx, rx, n, UINT8_MAX};
    return run(c, &s, 1, 8, deadline, done, SIZE_MAX);
}
bool nx_gd_spi_core_on_port(const void* c, const nx_spi_port_t* bus) {
    const nx_gd32_spi_endpoint_t* e = c;
    return e && bus && bus->ops == &nx_gd32_spi_ops && e->port == bus->context;
}
const nx_spi_transaction_ops_t nx_gd32_spi_transaction_ops = {.transfer =
                                                                  transfer};
