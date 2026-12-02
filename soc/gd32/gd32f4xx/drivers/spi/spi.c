/**
 * \file            spi.c
 * \brief           GD32F470 SPI0 full-duplex 8-bit polling and GPIO CS
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "drivers/spi/instance.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_spi.h"
#include "nexus/arch/arch.h"

#define SPI_PADS    (GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7)
#define CS_PAD      GPIO_PIN_4
#define ALL_PADS    (SPI_PADS | CS_PAD)
#define MODE_FIELDS UINT32_C(0x0000ff00)
#define AF_FIELDS   UINT32_C(0xfff00000)
#define FAULT_FLAGS                                                            \
    (SPI_STAT_CONFERR | SPI_STAT_RXORERR | SPI_STAT_FERR | SPI_STAT_CRCERR)

/** \brief Access to lifecycle and transfer shares one privileged task executor.
 */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief The platform owns the shared bank gate; this receipt owns SPI0. */
static bool gated(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_PAEN) != 0U &&
           (RCU_APB2EN & RCU_APB2EN_SPI0EN) != 0U;
}

/** \brief A locked GPIO field cannot be acquired or reliably restored. */
static bool locked(void) {
    return (GPIO_LOCK(GPIOA) & GPIO_LOCK_LKK) != 0U &&
           (GPIO_LOCK(GPIOA) & ALL_PADS) != 0U;
}

/** \brief Verify the installed push-pull CS and AF5 route independently of the
 * latch. */
static bool pin_route(void) {
    return (GPIO_CTL(GPIOA) & MODE_FIELDS) == UINT32_C(0xa900) &&
           (GPIO_AFSEL0(GPIOA) & AF_FIELDS) == UINT32_C(0x55500000) &&
           (GPIO_OMODE(GPIOA) & ALL_PADS) == 0U &&
           (GPIO_PUD(GPIOA) & MODE_FIELDS) == 0U &&
           (GPIO_OSPD(GPIOA) & MODE_FIELDS) == UINT32_C(0xaa00);
}

/** \brief Verify the port's output latch after the atomic CS operation. */
static bool cs_level(bool high) {
    GPIO_BOP(GPIOA) = high ? CS_PAD : (CS_PAD << 16U);
    nx_arch_dsb();
    return ((GPIO_OCTL(GPIOA) & CS_PAD) != 0U) == high;
}

/** \brief Reset the owner and verify disabled, idle SPI-mode registers. */
static bool reset_idle(void) {
    spi_i2s_deinit(SPI0);
    nx_arch_dsb();
    return (RCU_APB2RST & RCU_APB2RST_SPI0RST) == 0U && SPI_CTL0(SPI0) == 0U &&
           SPI_CTL1(SPI0) == 0U &&
           (SPI_I2SCTL(SPI0) & SPI_I2SCTL_I2SSEL) == 0U &&
           (SPI_STAT(SPI0) & (SPI_STAT_TRANS | SPI_STAT_RBNE | FAULT_FLAGS |
                              SPI_STAT_TBE)) == SPI_STAT_TBE;
}

nx_result_t nx_gd32_spi_admit(nx_gd32_spi_t* port,
                              const nx_gd32_spi_config_t* config) {
    if (!port || !config || config->registers != SPI0 ||
        config->gpio != GPIOA || config->clock_hz != 16000000U ||
        config->sck != 5U || config->miso != 6U || config->mosi != 7U ||
        config->cs != 4U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (port->config || (RCU_APB2EN & RCU_APB2EN_SPI0EN) != 0U ||
        (RCU_APB2RST & RCU_APB2RST_SPI0RST) != 0U ||
        NVIC_GetEnableIRQ(SPI0_IRQn) || NVIC_GetPendingIRQ(SPI0_IRQn) ||
        NVIC_GetActive(SPI0_IRQn))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_spi_prepare(nx_gd32_spi_t* port,
                                const nx_gd32_spi_config_t* config) {
    nx_result_t result = nx_gd32_spi_admit(port, config);
    if (result != NX_SUCCESS)
        return result;
    if ((RCU_AHB1EN & RCU_AHB1EN_PAEN) == 0U)
        return NX_ERROR_STATE;
    if (locked())
        return NX_ERROR_BUSY;
    port->config = config;
    port->fault = true;
    rcu_periph_clock_enable(RCU_SPI0);
    nx_arch_dsb();
    if (!gated() || !reset_idle())
        return NX_ERROR_IO;
    port->mode = GPIO_CTL(GPIOA) & MODE_FIELDS;
    port->type = GPIO_OMODE(GPIOA) & ALL_PADS;
    port->speed = GPIO_OSPD(GPIOA) & MODE_FIELDS;
    port->pull = GPIO_PUD(GPIOA) & MODE_FIELDS;
    port->af = GPIO_AFSEL0(GPIOA) & AF_FIELDS;
    port->output = GPIO_OCTL(GPIOA) & CS_PAD;
    port->pins_owned = true;
    if (!cs_level(true))
        return NX_ERROR_IO;
    gpio_output_options_set(GPIOA, GPIO_OTYPE_PP, GPIO_OSPEED_50MHZ, ALL_PADS);
    gpio_af_set(GPIOA, GPIO_AF_5, SPI_PADS);
    gpio_mode_set(GPIOA, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, CS_PAD);
    gpio_mode_set(GPIOA, GPIO_MODE_AF, GPIO_PUPD_NONE, SPI_PADS);
    nx_arch_dsb();
    if (!pin_route() || (GPIO_OCTL(GPIOA) & CS_PAD) == 0U)
        return NX_ERROR_IO;
    port->ready = true;
    port->fault = false;
    return NX_SUCCESS;
}

/** \brief Exclude provider receipts, all selected MMIO and wrapping spans. */
static bool buffer(const nx_gd32_spi_endpoint_t* endpoint, const void* p,
                   size_t n, size_t alignment) {
    return nx_io_dispatch_span(p, n, alignment) &&
           !nx_io_dispatch_overlap(p, n, endpoint, sizeof(*endpoint)) &&
           !nx_io_dispatch_overlap(p, n, endpoint->port,
                                   sizeof(*endpoint->port)) &&
           !nx_io_dispatch_overlap(p, n, endpoint->port->config,
                                   sizeof(*endpoint->port->config)) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)SPI0,
                                   0x400U) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)GPIOA,
                                   0x400U) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)RCU_BASE,
                                   0x400U);
}

/** \brief Poll hardware with the caller's absolute deadline and a stalled-clock
 * bound. */
static nx_result_t wait_flags(uint32_t mask, uint32_t expected,
                              nx_time_us_t deadline) {
    for (uint32_t polls = 0U; polls < 65536U; ++polls) {
        uint32_t flags = SPI_STAT(SPI0);
        if ((flags & FAULT_FLAGS) != 0U)
            return NX_ERROR_IO;
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        if ((flags & mask) == expected)
            return NX_SUCCESS;
    }
    return NX_ERROR_IO;
}

/** \brief A failed transfer only releases its retained CS once idle is proven.
 */
static nx_result_t recover(void* context) {
    nx_gd32_spi_t* port = context;
    if (!port || !port->ready)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (port->active)
        return NX_ERROR_BUSY;
    port->fault = true;
    if (!gated() || !reset_idle() || !cs_level(true) || !pin_route())
        return NX_ERROR_IO;
    port->fault = false;
    return NX_SUCCESS;
}

/** \brief Prove rate, GPIO ownership and all buffer extents before admission.
 */
static nx_result_t transfer(void* context, const uint8_t* tx, uint8_t* rx,
                            size_t length, nx_time_us_t deadline,
                            size_t* transferred) {
    const nx_gd32_spi_endpoint_t* endpoint = context;
    if (!endpoint || !endpoint->port || endpoint->cs_gpio != GPIOA ||
        endpoint->cs_pin != 4U || endpoint->mode > 3U ||
        endpoint->max_hz == 0U || !length || (!tx && !rx) ||
        deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_gd32_spi_t* port = endpoint->port;
    if (!port->ready || !port->config || port->fault)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!buffer(endpoint, transferred, sizeof(*transferred),
                _Alignof(size_t)) ||
        (tx && (!buffer(endpoint, tx, length, 1U) ||
                nx_io_dispatch_overlap(tx, length, transferred,
                                       sizeof(*transferred)))) ||
        (rx && (!buffer(endpoint, rx, length, 1U) ||
                nx_io_dispatch_overlap(rx, length, transferred,
                                       sizeof(*transferred)))) ||
        (tx && rx && tx != rx &&
         nx_io_dispatch_overlap(tx, length, rx, length)))
        return NX_ERROR_INVALID;
    uint32_t divisor = 0U;
    while (divisor < 7U &&
           (port->config->clock_hz >> (divisor + 1U)) > endpoint->max_hz)
        ++divisor;
    if ((port->config->clock_hz >> (divisor + 1U)) > endpoint->max_hz)
        return NX_ERROR_UNSUPPORTED;
    if (port->active)
        return NX_ERROR_BUSY;
    if (!gated()) {
        port->fault = true;
        return NX_ERROR_IO;
    }
    if ((SPI_STAT(SPI0) & SPI_STAT_TRANS) != 0U)
        return NX_ERROR_BUSY;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if (!pin_route() || (GPIO_OCTL(GPIOA) & CS_PAD) == 0U ||
        SPI_CTL0(SPI0) != 0U || SPI_CTL1(SPI0) != 0U ||
        (SPI_STAT(SPI0) & (FAULT_FLAGS | SPI_STAT_RBNE)) != 0U) {
        port->fault = true;
        return NX_ERROR_IO;
    }
    port->active = true;
    *transferred = 0U;
    uint32_t control = (uint32_t)(SPI_CTL0_MSTMOD | SPI_CTL0_SWNSSEN |
                                  SPI_CTL0_SWNSS | SPI_CTL0_SPIEN) |
                       (divisor << 3U) | endpoint->mode |
                       (endpoint->lsb_first ? (uint32_t)SPI_CTL0_LF : 0U);
    SPI_CTL0(SPI0) = control;
    nx_arch_dsb();
    nx_result_t result =
        SPI_CTL0(SPI0) == control && cs_level(false) ? NX_SUCCESS : NX_ERROR_IO;
    for (size_t i = 0U; i < length && result == NX_SUCCESS; ++i) {
        result = wait_flags(SPI_STAT_TBE, SPI_STAT_TBE, deadline);
        if (result != NX_SUCCESS)
            break;
        spi_i2s_data_transmit(SPI0, tx ? tx[i] : UINT8_MAX);
        result = wait_flags(SPI_STAT_RBNE, SPI_STAT_RBNE, deadline);
        if (result != NX_SUCCESS)
            break;
        uint8_t byte = (uint8_t)spi_i2s_data_receive(SPI0);
        if (rx)
            rx[i] = byte;
        ++*transferred;
    }
    if (result == NX_SUCCESS)
        result =
            wait_flags(SPI_STAT_TBE | SPI_STAT_TRANS, SPI_STAT_TBE, deadline);
    if (result == NX_SUCCESS) {
        /* Preserve the selected SCK polarity through the final CS edge. */
        if (!cs_level(true) || !pin_route())
            result = NX_ERROR_IO;
        SPI_CTL0(SPI0) = 0U;
        nx_arch_dsb();
        if (SPI_CTL0(SPI0) != 0U)
            result = NX_ERROR_IO;
        if (result == NX_SUCCESS &&
            nx_deadline_expired(deadline, nx_time_now_us()))
            result = NX_ERROR_TIMEOUT;
    }
    if (result != NX_SUCCESS) {
        port->fault = true;
        if (!reset_idle() || !cs_level(true))
            result = NX_ERROR_IO;
    }
    port->active = false;
    return result;
}

/** \brief Cold recovery restores only the fields and clock acquired by SPI0. */
nx_result_t nx_gd32_spi_close(nx_gd32_spi_t* port) {
    if (!port)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!port->config)
        return NX_SUCCESS;
    if (port->active)
        return NX_ERROR_BUSY;
    port->ready = false;
    if (port->pins_owned && !gated())
        return NX_ERROR_IO;
    if ((RCU_APB2EN & RCU_APB2EN_SPI0EN) != 0U && !reset_idle())
        return NX_ERROR_IO;
    if (port->pins_owned) {
        if ((RCU_AHB1EN & RCU_AHB1EN_PAEN) == 0U || locked() || !cs_level(true))
            return NX_ERROR_IO;
        gpio_mode_set(GPIOA, GPIO_MODE_INPUT, GPIO_PUPD_NONE, ALL_PADS);
        GPIO_AFSEL0(GPIOA) = (GPIO_AFSEL0(GPIOA) & ~AF_FIELDS) | port->af;
        GPIO_OMODE(GPIOA) =
            (GPIO_OMODE(GPIOA) & ~(uint32_t)ALL_PADS) | port->type;
        GPIO_OSPD(GPIOA) = (GPIO_OSPD(GPIOA) & ~MODE_FIELDS) | port->speed;
        GPIO_PUD(GPIOA) = (GPIO_PUD(GPIOA) & ~MODE_FIELDS) | port->pull;
        if (!cs_level(port->output != 0U))
            return NX_ERROR_IO;
        GPIO_CTL(GPIOA) = (GPIO_CTL(GPIOA) & ~MODE_FIELDS) | port->mode;
        nx_arch_dsb();
        if ((GPIO_CTL(GPIOA) & MODE_FIELDS) != port->mode ||
            (GPIO_AFSEL0(GPIOA) & AF_FIELDS) != port->af ||
            (GPIO_OSPD(GPIOA) & MODE_FIELDS) != port->speed ||
            (GPIO_OMODE(GPIOA) & ALL_PADS) != port->type ||
            (GPIO_PUD(GPIOA) & MODE_FIELDS) != port->pull)
            return NX_ERROR_IO;
        port->pins_owned = false;
    }
    rcu_periph_clock_disable(RCU_SPI0);
    nx_arch_dsb();
    if ((RCU_APB2EN & RCU_APB2EN_SPI0EN) != 0U)
        return NX_ERROR_IO;
    *port = (nx_gd32_spi_t){0};
    return NX_SUCCESS;
}

/** \brief Match the statically selected endpoint to its exact bus owner. */
static bool on_port(const void* context, const nx_spi_port_t* bus) {
    const nx_gd32_spi_endpoint_t* endpoint = context;
    return endpoint && bus && bus->ops == &nx_gd32_spi_ops &&
           endpoint->port == bus->context;
}
const nx_spi_ops_t nx_gd32_spi_ops = {.recover = recover};
const nx_spi_endpoint_ops_t nx_gd32_spi_endpoint_ops = {.transfer = transfer,
                                                        .on_port = on_port};
