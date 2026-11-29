/**
 * \file            spi_irq.c
 * \brief           Paired finite master SPI frames over one F103 SPI2 IRQ
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "spi_irq.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_spi.h"

#if !defined(STM32F103xB)
#error "SPI2 interrupt transfer requires the reviewed F103 startup profile"
#endif

#ifndef NX_STM32F1_SPI_STATUS
#define NX_STM32F1_SPI_STATUS(reg)            ((reg)->SR)
#define NX_STM32F1_SPI_SEND(reg, value, bits) LL_SPI_TransmitData8(reg, value)
#define NX_STM32F1_SPI_RECEIVE(reg, bits)     LL_SPI_ReceiveData8(reg)
#endif
#ifndef NX_STM32F1_IRQ_ENABLED
#define NX_STM32F1_IRQ_ENABLED(irq)             NVIC_GetEnableIRQ(irq)
#define NX_STM32F1_IRQ_PENDING(irq)             NVIC_GetPendingIRQ(irq)
#define NX_STM32F1_IRQ_ACTIVE(irq)              NVIC_GetActive(irq)
#define NX_STM32F1_IRQ_PRIORITY(irq)            NVIC_GetPriority(irq)
#define NX_STM32F1_IRQ_SET_PRIORITY(irq, value) NVIC_SetPriority((irq), (value))
#define NX_STM32F1_IRQ_ENABLE(irq)              NVIC_EnableIRQ(irq)
#define NX_STM32F1_IRQ_DISABLE(irq)             NVIC_DisableIRQ(irq)
#define NX_STM32F1_IRQ_CLEAR(irq)               NVIC_ClearPendingIRQ(irq)
#endif

#define SPI_PRIORITY 5U
#define SPI_SOURCES  (SPI_CR2_RXNEIE | SPI_CR2_ERRIE)
#define SPI_ERRORS   (SPI_SR_OVR | SPI_SR_MODF)
#define SPI_IDLE     (SPI_SR_TXE | SPI_SR_BSY)
#define SPI_DRAIN_US 700U

_Static_assert(SPI2_IRQn == 36 && (__NVIC_PRIO_BITS >= 3U),
               "Exact reviewed SPI2 vector and priority field");

static bool clock_live(void) {
    return (RCC->APB1ENR & RCC_APB1ENR_SPI2EN) != 0U;
}

static bool vector_idle(void) {
    return !NX_STM32F1_IRQ_ENABLED(SPI2_IRQn) &&
           !NX_STM32F1_IRQ_PENDING(SPI2_IRQn) &&
           !NX_STM32F1_IRQ_ACTIVE(SPI2_IRQn);
}

nx_result_t nx_stm32f1_spi_irq_admit(const nx_stm32f1_spi_irq_t* state,
                                     const nx_stm32f1_spi_config_t* config) {
    if (state == NULL || config == NULL || config->registers != SPI2 ||
        config->clock_hz != 8000000U) {
        return NX_ERROR_INVALID;
    }
    if (state->vector_owned) {
        return NX_ERROR_STATE;
    }
    const nx_result_t result = nx_stm32f1_spi_admit(&state->spi, config);
    if (result != NX_SUCCESS) {
        return result;
    }
    return vector_idle() ? NX_SUCCESS : NX_ERROR_BUSY;
}

nx_result_t nx_stm32f1_spi_irq_prepare(nx_stm32f1_spi_irq_t* state,
                                       const nx_stm32f1_spi_config_t* config) {
    nx_result_t result = nx_stm32f1_spi_irq_admit(state, config);
    if (result != NX_SUCCESS) {
        return result;
    }
    result = nx_stm32f1_spi_prepare(&state->spi, config);
    if (result != NX_SUCCESS) {
        return result;
    }
    state->prior_priority = (uint8_t)NX_STM32F1_IRQ_PRIORITY(SPI2_IRQn);
    state->vector_owned = true;
    NX_STM32F1_IRQ_SET_PRIORITY(SPI2_IRQn, SPI_PRIORITY);
    state->ready = NX_STM32F1_IRQ_PRIORITY(SPI2_IRQn) == SPI_PRIORITY;
    return state->ready ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Withdraw new interrupts before the Thread observes wire drain. */
static bool detach(void) {
    NX_STM32F1_IRQ_DISABLE(SPI2_IRQn);
    const bool detached =
        clock_live() && nx_stm32f1_write_masked(&SPI2->CR2, SPI_SOURCES, 0U);
    nx_arch_dsb();
    NX_STM32F1_IRQ_CLEAR(SPI2_IRQn);
    return detached;
}

static void begin_drain(nx_stm32f1_spi_irq_t* state, nx_result_t reason,
                        nx_time_us_t now) {
    if (state->draining) {
        return;
    }
    state->draining = true;
    state->terminal = reason;
    if (nx_deadline_finite_after(now, SPI_DRAIN_US, &state->drain_deadline) !=
        NX_SUCCESS) {
        state->drain_deadline = 0U;
    }
    (void)detach();
    (void)nx_request_transition(&state->request->base, NX_REQUEST_DRAINING);
}

/** \brief One byte in flight makes exact in-place data valid and bounds IRQ. */
static void send(const nx_stm32f1_spi_irq_t* state) {
    const uint8_t* tx = state->request->tx;
    const uint8_t value = tx != NULL ? tx[state->received] : UINT8_MAX;
    NX_STM32F1_SPI_SEND(SPI2, value, 8U);
}

void nx_stm32f1_spi_irq(nx_stm32f1_spi_irq_t* state) {
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (state == NULL || state->request == NULL || state->draining) {
        nx_arch_irq_restore(guard);
        return;
    }
    const nx_time_us_t now = nx_time_now_us();
    const bool clocked = clock_live();
    const uint32_t flags = clocked ? NX_STM32F1_SPI_STATUS(SPI2) : 0U;
    if (!clocked || (flags & SPI_ERRORS) != 0U) {
        begin_drain(state, NX_ERROR_IO, now);
    } else if (nx_deadline_expired(state->request->base.deadline, now)) {
        begin_drain(state, NX_ERROR_TIMEOUT, now);
    } else if ((flags & SPI_SR_RXNE) != 0U) {
        const uint8_t value = (uint8_t)NX_STM32F1_SPI_RECEIVE(SPI2, 8U);
        if (state->request->rx != NULL) {
            state->request->rx[state->received] = value;
        }
        ++state->received;
        if (state->received == state->request->length) {
            begin_drain(state, NX_SUCCESS, now);
        } else if ((flags & SPI_SR_TXE) != 0U) {
            send(state);
        } else {
            begin_drain(state, NX_ERROR_IO, now);
        }
    }
    nx_arch_irq_restore(guard);
}

static bool independent(const nx_stm32f1_spi_irq_endpoint_t* endpoint,
                        const void* pointer, size_t length, size_t alignment) {
    const nx_stm32f1_spi_irq_t* state = endpoint->port;
    return nx_io_dispatch_span(pointer, length, alignment) &&
           !nx_io_dispatch_overlap(pointer, length, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(pointer, length, endpoint,
                                   sizeof(*endpoint)) &&
           !nx_io_dispatch_overlap(pointer, length, state->spi.config,
                                   sizeof(*state->spi.config)) &&
           !nx_io_dispatch_overlap(pointer, length, SPI2, sizeof(*SPI2)) &&
           !nx_io_dispatch_overlap(pointer, length, GPIOB, sizeof(*GPIOB)) &&
           !nx_io_dispatch_overlap(pointer, length, RCC, sizeof(*RCC)) &&
           !nx_io_dispatch_overlap(pointer, length, NVIC, sizeof(*NVIC));
}

static bool request_valid(const nx_stm32f1_spi_irq_endpoint_t* endpoint,
                          const nx_spi_request_t* request) {
    if (!independent(endpoint, request, sizeof(*request),
                     _Alignof(nx_spi_request_t)) ||
        request->length == 0U || request->length > UINT16_MAX ||
        request->base.deadline == NX_DEADLINE_NEVER ||
        (request->tx == NULL && request->rx == NULL)) {
        return false;
    }
    const size_t bytes = request->length;
    return (request->tx == NULL ||
            independent(endpoint, request->tx, bytes, 1U)) &&
           (request->rx == NULL ||
            independent(endpoint, request->rx, bytes, 1U)) &&
           !nx_io_dispatch_overlap(request, sizeof(*request), request->tx,
                                   bytes) &&
           !nx_io_dispatch_overlap(request, sizeof(*request), request->rx,
                                   bytes) &&
           (request->tx == request->rx ||
            !nx_io_dispatch_overlap(request->tx, bytes, request->rx, bytes));
}

static bool arm(nx_stm32f1_spi_irq_t* state, uint32_t control) {
    NX_STM32F1_WRITE(&SPI2->CR1, control);
    nx_arch_dsb();
    if (SPI2->CR1 != control ||
        !nx_stm32f1_write_masked(&SPI2->CR1, SPI_CR1_SPE, SPI_CR1_SPE) ||
        !nx_stm32f1_spi_select_cs(&state->spi, true) ||
        !nx_stm32f1_write_masked(&SPI2->CR2, SPI_SOURCES, SPI_SOURCES)) {
        return false;
    }
    NX_STM32F1_IRQ_ENABLE(SPI2_IRQn);
    if (!NX_STM32F1_IRQ_ENABLED(SPI2_IRQn)) {
        return false;
    }
    send(state);
    return true;
}

static nx_result_t start(const nx_stm32f1_spi_irq_endpoint_t* endpoint,
                         nx_spi_request_t* request, bool admitted) {
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    nx_stm32f1_spi_irq_t* state = endpoint->port;
    if (state == NULL || !state->ready || state->closing || state->spi.fault) {
        return NX_ERROR_STATE;
    }
    if (endpoint->cs_gpio != state->spi.config->gpio ||
        endpoint->cs_pin != state->spi.config->cs || endpoint->mode > 3U ||
        endpoint->max_hz == 0U || endpoint->max_hz > 1000000U ||
        !request_valid(endpoint, request)) {
        return NX_ERROR_INVALID;
    }
    const nx_stm32f1_spi_endpoint_t wire = {
        &state->spi,      endpoint->cs_gpio, endpoint->max_hz,
        endpoint->cs_pin, endpoint->mode,    endpoint->lsb_first};
    uint32_t control, actual;
    nx_result_t result =
        nx_stm32f1_spi_control_word(&wire, 8U, &control, &actual);
    if (result != NX_SUCCESS) {
        return result;
    }
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    if (state->request != NULL || !clock_live() || !vector_idle() ||
        SPI2->CR2 != 0U || (SPI2->CR1 & SPI_CR1_SPE) != 0U ||
        (NX_STM32F1_SPI_STATUS(SPI2) & (SPI_IDLE | SPI_SR_RXNE | SPI_ERRORS)) !=
            SPI_SR_TXE) {
        result = NX_ERROR_BUSY;
    } else if (nx_deadline_expired(request->base.deadline, now)) {
        result = NX_ERROR_TIMEOUT;
    } else {
        result = admitted
                     ? nx_request_transition(&request->base, NX_REQUEST_ACTIVE)
                     : nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
        if (result == NX_SUCCESS) {
            state->request = request;
            state->spi.active = true;
            state->draining = false;
            state->received = 0U;
            if (!arm(state, control)) {
                begin_drain(state, NX_ERROR_IO, now);
            }
        }
    }
    nx_arch_irq_restore(guard);
    return result;
}

static nx_result_t submit(void* context, nx_spi_request_t* request) {
    return start(context, request, false);
}

static nx_result_t start_admitted(void* context, nx_spi_request_t* request) {
    return start(context, request, true);
}

static nx_result_t cancel(void* context, nx_spi_request_t* request) {
    nx_stm32f1_spi_irq_t* state = context;
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    const bool matches = request != NULL && state->request == request;
    if (matches) {
        begin_drain(state, NX_ERROR_CANCELLED, nx_time_now_us());
    }
    nx_arch_irq_restore(guard);
    return matches ? NX_SUCCESS : NX_ERROR_STATE;
}

/** \brief Retire DR and clock before withdrawing CS and the buffer loan. */
static bool settle(nx_stm32f1_spi_irq_t* state, bool grace_expired) {
    const bool detached = detach();
    if (!clock_live() || !vector_idle()) {
        return false;
    }
    const uint32_t flags = NX_STM32F1_SPI_STATUS(SPI2);
    bool idle = detached && (flags & (SPI_IDLE | SPI_ERRORS)) == SPI_SR_TXE;
    if (idle) {
        if ((flags & SPI_SR_RXNE) != 0U) {
            (void)NX_STM32F1_SPI_RECEIVE(SPI2, 8U);
        }
        idle = nx_stm32f1_write_masked(&SPI2->CR1, SPI_CR1_SPE, 0U) &&
               (NX_STM32F1_SPI_STATUS(SPI2) &
                (SPI_SR_RXNE | SPI_SR_BSY | SPI_ERRORS)) == 0U;
    }
    if (!idle && grace_expired) {
        if (state->terminal == NX_SUCCESS) {
            state->terminal = NX_ERROR_IO;
        }
        state->spi.fault = true;
        idle = nx_stm32f1_spi_reset(state->spi.config);
        /* Reset can retire the peripheral before its pending IRQ is visible. */
        nx_arch_dsb();
        idle = idle && clock_live() && SPI2->CR2 == 0U && vector_idle();
    }
    if (!idle || !nx_stm32f1_spi_select_cs(&state->spi, false)) {
        if (idle && state->terminal == NX_SUCCESS) {
            state->terminal = NX_ERROR_IO;
        }
        return false;
    }
    nx_spi_request_t* request = state->request;
    state->request = NULL;
    state->spi.active = false;
    state->spi.fault |= state->terminal == NX_ERROR_IO;
    nx_request_settle(&request->base, state->terminal, state->received);
    return true;
}

static void service(void* context) {
    nx_stm32f1_spi_irq_t* state = context;
    if (!nx_stm32f1_cold_context() || state->request == NULL) {
        return;
    }
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    if (!state->draining &&
        nx_deadline_expired(state->request->base.deadline, now)) {
        begin_drain(state, NX_ERROR_TIMEOUT, now);
    }
    if (state->draining) {
        const bool expired = nx_deadline_expired(state->drain_deadline, now);
        if (!settle(state, expired) && expired) {
            (void)nx_request_transition(&state->request->base,
                                        NX_REQUEST_QUARANTINED);
        }
    }
    nx_arch_irq_restore(guard);
}

static nx_result_t stop(void* context) {
    nx_stm32f1_spi_irq_t* state = context;
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    state->closing = true;
    if (state->request != NULL) {
        (void)cancel(state, state->request);
        service(state);
        if (state->request != NULL) {
            return NX_ERROR_BUSY;
        }
    }
    if (state->vector_owned) {
        (void)detach();
        if (!vector_idle() || (clock_live() && SPI2->CR2 != 0U)) {
            return NX_ERROR_IO;
        }
        NX_STM32F1_IRQ_SET_PRIORITY(SPI2_IRQn, state->prior_priority);
        if (NX_STM32F1_IRQ_PRIORITY(SPI2_IRQn) != state->prior_priority) {
            return NX_ERROR_IO;
        }
        state->vector_owned = false;
    }
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_spi_irq_close(nx_stm32f1_spi_irq_t* state) {
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    const nx_result_t stopped = stop(state);
    if (stopped != NX_SUCCESS) {
        return stopped;
    }
    const nx_result_t result = nx_stm32f1_spi_close(&state->spi);
    if (result == NX_SUCCESS) {
        *state = (nx_stm32f1_spi_irq_t){0};
    }
    return result;
}

static nx_result_t recover(void* context) {
    nx_stm32f1_spi_irq_t* state = context;
    if (!state->ready || state->closing) {
        return NX_ERROR_STATE;
    }
    if (!vector_idle()) {
        return NX_ERROR_BUSY;
    }
    return nx_stm32f1_spi_ops.recover(&state->spi);
}

static bool on_port(const void* context, const nx_spi_port_t* port) {
    const nx_stm32f1_spi_irq_endpoint_t* endpoint = context;
    return port->ops == &nx_stm32f1_spi_irq_ops &&
           port->context == endpoint->port;
}

const nx_spi_ops_t nx_stm32f1_spi_irq_ops = {
    .recover = recover, .cancel = cancel, .service = service, .stop = stop};
const nx_spi_endpoint_ops_t nx_stm32f1_spi_irq_endpoint_ops = {
    .submit = submit, .start_admitted = start_admitted, .on_port = on_port};
