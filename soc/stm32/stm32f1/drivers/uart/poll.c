/**
 * \file            poll.c
 * \brief           Bounded USART2 task polling without a ring or IRQ.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "poll.h"
#include "dispatch_checks.h"
#include "nexus_config.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_gpio.h"
#include "stm32f1xx_ll_usart.h"
#include "system/platform.h"

#if !defined(STM32F103xB)
#error "The reviewed polling route requires an STM32F103 medium-density part"
#endif

#ifndef NX_STM32F1_UART_STATUS
#define NX_STM32F1_UART_STATUS(reg)         ((reg)->SR)
#define NX_STM32F1_UART_RECEIVE(reg)        LL_USART_ReceiveData8(reg)
#define NX_STM32F1_UART_TRANSMIT(reg, data) LL_USART_TransmitData8(reg, data)
#endif
#ifndef NX_STM32F1_IRQ_ENABLED
#define NX_STM32F1_IRQ_ENABLED(irq) NVIC_GetEnableIRQ(irq)
#define NX_STM32F1_IRQ_PENDING(irq) NVIC_GetPendingIRQ(irq)
#define NX_STM32F1_IRQ_ACTIVE(irq)  NVIC_GetActive(irq)
#endif
#ifndef NEXUS_CLOCK_APB1_HZ
#define NEXUS_CLOCK_APB1_HZ 8000000U
#endif

#define TX_PAD    (UINT32_C(1) << 2U)
#define RX_PAD    (UINT32_C(1) << 3U)
#define TX_AF     ((uint32_t)(GPIO_CRL_CNF0_1 | LL_GPIO_SPEED_FREQ_LOW) << 8U)
#define RX_INPUT  ((uint32_t)GPIO_CRL_CNF0_0 << 12U)
#define CONTROLS  (USART_CR1_UE | USART_CR1_RE | USART_CR1_TE)
#define RX_ERRORS (USART_SR_FE | USART_SR_NE | USART_SR_ORE)
#define RX_STATUS (RX_ERRORS | USART_SR_RXNE)

enum {
    AFIO_GATE = 1U,
    USART_GATE = 2U,
    CONFIGURED = 4U,
    LIFE = 8U,
    CLOSING = 16U,
};

static bool release_gate(nx_stm32f1_uart_poll_t* state, uint8_t effect,
                         volatile uint32_t* gate, uint32_t bit) {
    if ((state->effects & effect) == 0U)
        return true;
    if (!nx_stm32f1_write_masked(gate, bit, 0U))
        return false;
    state->effects &= (uint8_t)~effect;
    return true;
}

static nx_result_t default_route(nx_stm32f1_uart_poll_t* state) {
    if ((RCC->APB2ENR & RCC_APB2ENR_AFIOEN) == 0U) {
        state->effects |= AFIO_GATE;
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN,
                                     RCC_APB2ENR_AFIOEN))
            return NX_ERROR_IO;
    }
    const bool remapped = (AFIO->MAPR & AFIO_MAPR_USART2_REMAP) != 0U;
    if (!release_gate(state, AFIO_GATE, &RCC->APB2ENR, RCC_APB2ENR_AFIOEN))
        return NX_ERROR_IO;
    return remapped ? NX_ERROR_BUSY : NX_SUCCESS;
}

nx_result_t nx_stm32f1_uart_poll_prepare(nx_stm32f1_uart_poll_t* state,
                                         uint32_t clock_hz, uint32_t baud) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || baud < 1200U || baud > 500000U ||
        clock_hz != NEXUS_CLOCK_APB1_HZ)
        return NX_ERROR_INVALID;
    const uint32_t divisor = (clock_hz + baud / 2U) / baud;
    if (divisor < 16U || divisor > UINT16_MAX)
        return NX_ERROR_UNSUPPORTED;
    if (!nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if (state->effects != 0U || state->pads.registers != NULL ||
        NX_STM32F1_IRQ_ENABLED(USART2_IRQn) ||
        NX_STM32F1_IRQ_PENDING(USART2_IRQn) ||
        NX_STM32F1_IRQ_ACTIVE(USART2_IRQn))
        return NX_ERROR_BUSY;
    nx_result_t result = default_route(state);
    if (result != NX_SUCCESS)
        return result;
    if ((RCC->APB1ENR & RCC_APB1ENR_USART2EN) == 0U) {
        state->effects |= USART_GATE;
        if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_USART2EN,
                                     RCC_APB1ENR_USART2EN))
            return NX_ERROR_IO;
    }
    if (USART2->CR1 != 0U || USART2->CR2 != 0U || USART2->CR3 != 0U ||
        USART2->BRR != 0U || USART2->GTPR != 0U ||
        (NX_STM32F1_UART_STATUS(USART2) & RX_STATUS) != 0U)
        return NX_ERROR_BUSY;
    result = nx_stm32f1_pads_capture(&state->pads, GPIOA, TX_PAD | RX_PAD);
    if (result != NX_SUCCESS)
        return result;
    result = nx_stm32f1_pads_apply(&state->pads, TX_AF | RX_INPUT, 0U, TX_PAD);
    if (result != NX_SUCCESS)
        return result;
    state->effects |= CONFIGURED;
    if (!nx_stm32f1_write_masked(&USART2->BRR, UINT16_MAX, divisor) ||
        !nx_stm32f1_write_masked(&USART2->CR1, CONTROLS, CONTROLS))
        return NX_ERROR_IO;
    /* At most one character in DR and another on the wire. */
    state->drain_us = 20000000U / baud + 100U;
    state->effects |= LIFE;
    return NX_SUCCESS;
}

static bool separate(const nx_stm32f1_uart_poll_t* state, const void* storage,
                     size_t bytes) {
    return !nx_io_dispatch_overlap(storage, bytes, state, sizeof(*state));
}

static nx_result_t submit(void* context, nx_uart_tx_request_t* request) {
    nx_stm32f1_uart_poll_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if ((state->effects & (LIFE | CLOSING)) != LIFE)
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    if (!nx_io_dispatch_span(request, sizeof(*request),
                             _Alignof(nx_uart_tx_request_t)) ||
        !separate(state, request, sizeof(*request)) || request->length == 0U ||
        !nx_io_dispatch_span(request->data, request->length, 1U) ||
        !separate(state, request->data, request->length) ||
        nx_io_dispatch_overlap(request, sizeof(*request), request->data,
                               request->length))
        return NX_ERROR_INVALID;
    if (nx_deadline_expired(request->base.deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    const nx_result_t result =
        nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        state->active = request;
        state->sent = 0U;
        state->terminal = NX_SUCCESS;
    }
    return result;
}

static void drain(nx_stm32f1_uart_poll_t* state, nx_result_t terminal,
                  nx_time_us_t now) {
    state->terminal = terminal;
    if (nx_deadline_finite_after(now, state->drain_us,
                                 &state->drain_deadline) != NX_SUCCESS)
        state->drain_deadline = 0U;
    (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
}

static nx_result_t cancel(void* context, nx_uart_tx_request_t* request) {
    nx_stm32f1_uart_poll_t* state = context;
    if (request == NULL)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (request == state->active) {
        if (state->terminal == NX_SUCCESS)
            drain(state, NX_ERROR_CANCELLED, nx_time_now_us());
        return NX_SUCCESS;
    }
    return nx_request_state(&request->base) == NX_REQUEST_SETTLED
               ? NX_SUCCESS
               : NX_ERROR_STATE;
}

static void service(void* context) {
    nx_stm32f1_uart_poll_t* state = context;
    if (!nx_stm32f1_cold_context() || state->active == NULL)
        return;
    nx_uart_tx_request_t* request = state->active;
    const nx_time_us_t now = nx_time_now_us();
    const uint32_t status = NX_STM32F1_UART_STATUS(USART2);
    if (state->terminal == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, now))
        drain(state, NX_ERROR_TIMEOUT, now);
    if (state->terminal == NX_SUCCESS && state->sent < request->length) {
        if ((status & USART_SR_TXE) != 0U) {
            NX_STM32F1_UART_TRANSMIT(USART2, request->data[state->sent]);
            ++state->sent;
        }
        return;
    }
    if (state->sent == 0U || (status & USART_SR_TC) != 0U) {
        state->active = NULL;
        nx_request_settle(&request->base, state->terminal, state->sent);
    } else if (state->terminal != NX_SUCCESS &&
               nx_deadline_expired(state->drain_deadline, now)) {
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
    }
}

static bool read_destination(const nx_stm32f1_uart_poll_t* state,
                             const void* storage, size_t bytes) {
    const nx_uart_tx_request_t* active = state->active;
    return separate(state, storage, bytes) &&
           (active == NULL ||
            (!nx_io_dispatch_overlap(storage, bytes, active, sizeof(*active)) &&
             !nx_io_dispatch_overlap(storage, bytes, active->data,
                                     active->length)));
}

static nx_result_t read_bytes(void* context, uint8_t* bytes, size_t capacity,
                              size_t* count) {
    const nx_stm32f1_uart_poll_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if ((state->effects & (LIFE | CLOSING)) != LIFE)
        return NX_ERROR_STATE;
    if (capacity == 0U || !nx_io_dispatch_span(bytes, capacity, 1U) ||
        !nx_io_dispatch_span(count, sizeof(*count), _Alignof(size_t)) ||
        !read_destination(state, bytes, capacity) ||
        !read_destination(state, count, sizeof(*count)) ||
        nx_io_dispatch_overlap(bytes, capacity, count, sizeof(*count)))
        return NX_ERROR_INVALID;
    const uint32_t status = NX_STM32F1_UART_STATUS(USART2);
    *count = 0U;
    if ((status & RX_STATUS) == 0U)
        return NX_ERROR_EMPTY;
    const uint8_t byte = NX_STM32F1_UART_RECEIVE(USART2);
    if ((status & USART_SR_RXNE) != 0U) {
        bytes[0] = byte;
        *count = 1U;
    }
    return (status & RX_ERRORS) != 0U ? NX_ERROR_OVERFLOW : NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    nx_stm32f1_uart_poll_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if ((state->effects & CONFIGURED) == 0U)
        return NX_SUCCESS;
    state->effects |= CLOSING;
    if (state->active != NULL) {
        (void)cancel(state, state->active);
        service(state);
        if (state->active != NULL)
            return NX_ERROR_BUSY;
    }
    if (!nx_stm32f1_write_masked(&USART2->CR1, CONTROLS, 0U))
        return NX_ERROR_IO;
    if ((NX_STM32F1_UART_STATUS(USART2) & RX_STATUS) != 0U)
        (void)NX_STM32F1_UART_RECEIVE(USART2);
    if ((NX_STM32F1_UART_STATUS(USART2) & RX_STATUS) != 0U ||
        !nx_stm32f1_write_masked(&USART2->BRR, UINT16_MAX, 0U))
        return NX_ERROR_IO;
    state->effects &= (uint8_t) ~(CONFIGURED | LIFE);
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_uart_poll_close(nx_stm32f1_uart_poll_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    nx_result_t result = stop(state);
    if (result != NX_SUCCESS)
        return result;
    result = nx_stm32f1_pads_restore(&state->pads);
    if (result != NX_SUCCESS)
        return result;
    if (!release_gate(state, USART_GATE, &RCC->APB1ENR, RCC_APB1ENR_USART2EN) ||
        !release_gate(state, AFIO_GATE, &RCC->APB2ENR, RCC_APB2ENR_AFIOEN))
        return NX_ERROR_IO;
    *state = (nx_stm32f1_uart_poll_t){0};
    return NX_SUCCESS;
}

const nx_uart_ops_t nx_stm32f1_uart_poll_ops = {
    .submit = submit,
    .cancel = cancel,
    .service = service,
    .read_bytes = read_bytes,
    .stop = stop,
};
