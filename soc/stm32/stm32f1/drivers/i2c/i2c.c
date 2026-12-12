/**
 * \file            i2c.c
 * \brief           STM32F103 standard-mode I2C1 polling and repeated START
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "drivers/i2c/instance.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_i2c.h"
#include "system/platform.h"

#if !defined(STM32F103xB)
#error "The selected polling mode requires the reviewed STM32F103xB route"
#endif

#if defined(NX_STM32F1_I2C_EXCLUSIVE_RECOVERY) ||                              \
    defined(NEXUS_CMSIS_HOST_MODEL)
#define NX_F1_I2C_FILTER_RECOVERY 1
#else
#define NX_F1_I2C_FILTER_RECOVERY 0
#endif

#define SCL_PIN        (1U << 6U)
#define SDA_PIN        (1U << 7U)
#define LINES          (SCL_PIN | SDA_PIN)
#define SCL_FIELD      (UINT32_C(0xf) << 24U)
#define SCL_OUTPUT_OD  (UINT32_C(0x6) << 24U)
#define SCL_AF_OD      (UINT32_C(0xe) << 24U)
#define PADS_OUTPUT_OD (UINT32_C(0x66) << 24U)
#define PADS_AF_OD     (UINT32_C(0xee) << 24U)
#define ERROR_FLAGS    (I2C_SR1_AF | I2C_SR1_ARLO | I2C_SR1_BERR | I2C_SR1_OVR)

enum {
    AFIO_EFFECT = 1U,
    CLOCK_EFFECT = 2U,
    CONFIG_EFFECT = 4U,
    LIVE = 8U,
    ACTIVE = 16U,
    FAULT = 32U,
    SCL_HELD = 64U,
    FILTER_PADS = 128U,
    FILTER_EDGE_SETTLE_US = 10U,
    STOP_SETTLE_US = 1000U
};

static bool lines_high(void) {
    return (READ_REG(GPIOB->IDR) & LINES) == LINES;
}

static bool clock_profile(void) {
    const uint32_t masks = RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1;
    return (READ_REG(RCC->CFGR) & masks) == RCC_CFGR_SWS_HSI;
}

static bool local_reset(nx_stm32f1_i2c_t* state);

#if NX_F1_I2C_FILTER_RECOVERY
/** \brief Retry release and mux restoration before enabling the controller. */
static bool restore_filter_pads(nx_stm32f1_i2c_t* state) {
    if ((state->effects & FILTER_PADS) == 0U) {
        return true;
    }
    WRITE_REG(GPIOB->BSRR, LINES);
    nx_arch_dsb();
    if (nx_stm32f1_pads_apply(&state->pads, PADS_AF_OD, 0U, LINES) !=
        NX_SUCCESS) {
        return false;
    }
    state->effects &= (uint8_t)~FILTER_PADS;
    return true;
}
#endif

static bool configure(void) {
    /* 80 kHz leaves HSI margin under the ES096 2.8.5 88 kHz ceiling. */
    LL_I2C_ConfigSpeed(I2C1, 8000000U, 80000U, LL_I2C_DUTYCYCLE_2);
    WRITE_REG(I2C1->OAR1, UINT32_C(1) << 14U);
    LL_I2C_Enable(I2C1);
    nx_arch_dsb();
    return READ_REG(I2C1->CR1) == I2C_CR1_PE && READ_REG(I2C1->CR2) == 8U &&
           READ_REG(I2C1->CCR) == 50U && READ_REG(I2C1->TRISE) == 9U &&
           READ_REG(I2C1->OAR1) == (UINT32_C(1) << 14U);
}

static bool restore_afio(nx_stm32f1_i2c_t* state) {
    if ((state->effects & AFIO_EFFECT) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN, 0U)) {
            return false;
        }
        state->effects &= (uint8_t)~AFIO_EFFECT;
    }
    return true;
}

nx_result_t nx_stm32f1_i2c_prepare(nx_stm32f1_i2c_t* state, uint32_t clock_hz,
                                   uint32_t max_hz) {
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    if (clock_hz != 8000000U || max_hz != 80000U || !nx_stm32f1_system_live() ||
        !clock_profile()) {
        return NX_ERROR_UNSUPPORTED;
    }
    if (state->effects != 0U || state->pads.registers != NULL ||
        (READ_REG(RCC->APB1ENR) & RCC_APB1ENR_I2C1EN) != 0U ||
        (READ_REG(RCC->APB1RSTR) & RCC_APB1RSTR_I2C1RST) != 0U) {
        return NX_ERROR_BUSY;
    }
    if ((READ_REG(RCC->APB2ENR) & RCC_APB2ENR_AFIOEN) == 0U) {
        state->effects |= AFIO_EFFECT;
        if (!nx_stm32f1_write_masked(&RCC->APB2ENR, RCC_APB2ENR_AFIOEN,
                                     RCC_APB2ENR_AFIOEN)) {
            return NX_ERROR_IO;
        }
    }
    const bool remapped = (READ_REG(AFIO->MAPR) & AFIO_MAPR_I2C1_REMAP) != 0U;
    if (!restore_afio(state)) {
        return NX_ERROR_IO;
    }
    if (remapped) {
        return NX_ERROR_BUSY;
    }
    state->effects |= CLOCK_EFFECT;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_I2C1EN,
                                 RCC_APB1ENR_I2C1EN)) {
        return NX_ERROR_IO;
    }
    if (READ_REG(I2C1->CR1) != 0U || READ_REG(I2C1->CR2) != 0U) {
        return NX_ERROR_BUSY;
    }
    nx_result_t result =
        nx_stm32f1_pads_capture(&state->pads, GPIOB, (uint16_t)LINES);
    if (result != NX_SUCCESS) {
        return result;
    }
    result = nx_stm32f1_pads_apply(&state->pads, PADS_AF_OD, 0U, LINES);
    if (result != NX_SUCCESS) {
        return result;
    }
    state->effects |= CONFIG_EFFECT;
    if (!configure()) {
        return NX_ERROR_IO;
    }
    state->effects |= LIVE;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_i2c_close(nx_stm32f1_i2c_t* state) {
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    if ((state->effects & ACTIVE) != 0U) {
        return NX_ERROR_BUSY;
    }
#if NX_F1_I2C_FILTER_RECOVERY
    if (!restore_filter_pads(state)) {
        return NX_ERROR_IO;
    }
#endif
    state->effects &= (uint8_t)~LIVE;
    if ((state->effects & CONFIG_EFFECT) != 0U) {
        if (!local_reset(state)) {
            return NX_ERROR_IO;
        }
        state->effects &= (uint8_t)~CONFIG_EFFECT;
    }
    nx_result_t result = nx_stm32f1_pads_restore(&state->pads);
    if (result != NX_SUCCESS) {
        return result;
    }
    if ((state->effects & CLOCK_EFFECT) != 0U) {
        if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_I2C1EN, 0U)) {
            return NX_ERROR_IO;
        }
        state->effects &= (uint8_t)~CLOCK_EFFECT;
    }
    if (!restore_afio(state)) {
        return NX_ERROR_IO;
    }
    state->effects = 0U;
    return NX_SUCCESS;
}

/** \brief Acknowledge only errors in the observed SR1 snapshot. */
static nx_result_t acknowledge_error(nx_stm32f1_i2c_t* state, uint32_t status) {
    const uint32_t errors = status & ERROR_FLAGS;
    if (errors == 0U) {
        return NX_SUCCESS;
    }
    WRITE_REG(I2C1->SR1, ~errors);
    /* The local fault survives even if arbitration decides the bus result. */
    const bool bus_error = (errors & (I2C_SR1_BERR | I2C_SR1_OVR)) != 0U;
    if (bus_error) {
        state->effects |= FAULT;
    }
    if ((errors & I2C_SR1_ARLO) != 0U) {
        return NX_ERROR_ARBITRATION;
    }
    return bus_error ? NX_ERROR_IO : NX_ERROR_NACK;
}

static nx_result_t wait_event(nx_stm32f1_i2c_t* state, uint32_t mask,
                              nx_time_us_t deadline) {
    while (!nx_deadline_expired(deadline, nx_time_now_us())) {
        const uint32_t status = READ_REG(I2C1->SR1);
        const nx_result_t error = acknowledge_error(state, status);
        if (error != NX_SUCCESS) {
            return error;
        }
        if ((status & mask) == mask) {
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}

static void command(uint32_t controls) {
    /* Never copy a hardware-cleared START/STOP from a stale CR1 snapshot. */
    WRITE_REG(I2C1->CR1, I2C_CR1_PE | controls);
}

static void clear_address(void) {
    /* ADDR is acknowledged by an ordered SR1/SR2 read pair. */
    (void)READ_REG(I2C1->SR1);
    (void)READ_REG(I2C1->SR2);
}

bool nx_stm32f1_i2c_scl_hold(void) {
    /* The F1 errata's byte-critical windows need an actual electrical hold. */
    WRITE_REG(GPIOB->BSRR, SCL_PIN << 16U);
    nx_arch_dsb();
    return (READ_REG(GPIOB->ODR) & SCL_PIN) == 0U &&
           nx_stm32f1_write_masked(&GPIOB->CRL, SCL_FIELD, SCL_OUTPUT_OD) &&
           (READ_REG(GPIOB->IDR) & SCL_PIN) == 0U;
}

bool nx_stm32f1_i2c_scl_release(void) {
    if (!nx_stm32f1_write_masked(&GPIOB->CRL, SCL_FIELD, SCL_AF_OD)) {
        return false;
    }
    WRITE_REG(GPIOB->BSRR, SCL_PIN);
    nx_arch_dsb();
    return (READ_REG(GPIOB->ODR) & SCL_PIN) != 0U;
}

static bool hold_scl(nx_stm32f1_i2c_t* state) {
    state->effects |= SCL_HELD;
    return nx_stm32f1_i2c_scl_hold();
}

static bool release_scl(nx_stm32f1_i2c_t* state) {
    if ((state->effects & SCL_HELD) == 0U) {
        return true;
    }
    if (!nx_stm32f1_i2c_scl_release()) {
        return false;
    }
    state->effects &= (uint8_t)~SCL_HELD;
    return true;
}

static bool local_reset(nx_stm32f1_i2c_t* state) {
    /* ES096 2.8.4 calls this CR2, but RM0008 locates SWRST in CR1. */
    WRITE_REG(I2C1->CR1, I2C_CR1_SWRST);
    nx_arch_dsb();
    if ((READ_REG(I2C1->CR1) & I2C_CR1_SWRST) == 0U || !release_scl(state) ||
        !lines_high()) {
        return false;
    }
    /* RM0008 requires both wires released before withdrawing SWRST. */
    WRITE_REG(I2C1->CR1, 0U);
    nx_arch_dsb();
    return READ_REG(I2C1->CR1) == 0U &&
           (READ_REG(I2C1->SR2) & I2C_SR2_MSL) == 0U;
}

static void read_byte(uint8_t* data, size_t* moved) {
    *data = LL_I2C_ReceiveData8(I2C1);
    ++*moved;
}

static nx_result_t receive(nx_stm32f1_i2c_t* state, uint8_t* data,
                           size_t remaining, uint32_t end,
                           nx_time_us_t deadline, size_t* moved) {
    if (remaining == 1U) {
        command(0U);
        if (!hold_scl(state)) {
            return NX_ERROR_IO;
        }
        clear_address();
        command(end);
    } else if (remaining == 2U) {
        if (!hold_scl(state)) {
            return NX_ERROR_IO;
        }
        clear_address();
        command(I2C_CR1_POS);
        if (!release_scl(state)) {
            return NX_ERROR_IO;
        }
        nx_result_t ready = wait_event(state, I2C_SR1_BTF, deadline);
        if (ready != NX_SUCCESS) {
            return ready;
        }
        if (!hold_scl(state)) {
            return NX_ERROR_IO;
        }
        command(end | I2C_CR1_POS);
        read_byte(data++, moved);
    } else {
        clear_address();
        /* BTF stretches the clock if task or IRQ latency outlasts RXNE. */
        while (remaining > 3U) {
            nx_result_t ready = wait_event(state, I2C_SR1_BTF, deadline);
            if (ready != NX_SUCCESS) {
                return ready;
            }
            read_byte(data++, moved);
            --remaining;
        }
        nx_result_t ready = wait_event(state, I2C_SR1_BTF, deadline);
        if (ready != NX_SUCCESS) {
            return ready;
        }
        command(0U);
        if (!hold_scl(state)) {
            return NX_ERROR_IO;
        }
        read_byte(data++, moved);
        command(end);
        read_byte(data++, moved);
    }
    if (!release_scl(state)) {
        return NX_ERROR_IO;
    }
    nx_result_t ready = wait_event(state, I2C_SR1_RXNE, deadline);
    if (ready == NX_SUCCESS) {
        read_byte(data, moved);
    }
    return ready;
}

static nx_result_t transmit(nx_stm32f1_i2c_t* state, const uint8_t* data,
                            size_t length, uint32_t end, nx_time_us_t deadline,
                            size_t* moved) {
    clear_address();
    nx_result_t ready = wait_event(state, I2C_SR1_TXE, deadline);
    for (size_t index = 0U; index < length && ready == NX_SUCCESS; ++index) {
        WRITE_REG(I2C1->DR, data[index]);
        ++*moved;
        /* A completed byte stretches SCL until the next software write. */
        ready = wait_event(state, I2C_SR1_BTF, deadline);
    }
    if (ready == NX_SUCCESS) {
        /* An unowned bus cannot be stopped or restarted by this port. */
        if ((READ_REG(I2C1->SR2) & I2C_SR2_MSL) == 0U) {
            state->effects |= FAULT;
            return NX_ERROR_IO;
        }
        command(end);
    }
    return ready;
}

static bool master_active(void) {
    return (READ_REG(I2C1->CR1) & I2C_CR1_STOP) != 0U ||
           (READ_REG(I2C1->SR2) & I2C_SR2_MSL) != 0U;
}

/** \brief A late arbitration loss or bus fault supersedes a protocol NACK. */
static nx_result_t settle_error(nx_stm32f1_i2c_t* state, nx_result_t earlier) {
    const nx_result_t latest = acknowledge_error(state, READ_REG(I2C1->SR1));
    if (earlier == NX_SUCCESS || latest == NX_ERROR_ARBITRATION ||
        latest == NX_ERROR_IO) {
        return latest;
    }
    return earlier;
}

static nx_result_t settle(nx_stm32f1_i2c_t* state, nx_result_t result,
                          bool awaiting_start) {
    if (result != NX_ERROR_ARBITRATION) {
        result = settle_error(state, result);
    }
    if (result == NX_ERROR_ARBITRATION) {
        if (!release_scl(state)) {
            state->effects |= FAULT;
            return NX_ERROR_IO;
        }
        return result;
    }
    if (awaiting_start || (state->effects & SCL_HELD) != 0U ||
        (result != NX_SUCCESS && ((READ_REG(I2C1->CR1) & I2C_CR1_START) != 0U ||
                                  (READ_REG(I2C1->SR1) & I2C_SR1_SB) != 0U))) {
        state->effects |= FAULT;
        return local_reset(state) ? result : NX_ERROR_IO;
    }
    if (result != NX_SUCCESS && (READ_REG(I2C1->CR1) & I2C_CR1_STOP) == 0U) {
        if ((READ_REG(I2C1->SR2) & I2C_SR2_MSL) != 0U) {
            command(I2C_CR1_STOP);
        } else if (result == NX_ERROR_NACK) {
            /* No STOP was issued. Keep the NACK and require recovery. */
            state->effects |= FAULT;
        }
    }
    const nx_time_us_t start = nx_time_now_us();
    while (master_active()) {
        result = settle_error(state, result);
        if (result == NX_ERROR_ARBITRATION) {
            return result;
        }
        if (nx_time_now_us() - start >= STOP_SETTLE_US) {
            state->effects |= FAULT;
            return local_reset(state) && result != NX_SUCCESS ? result
                                                              : NX_ERROR_IO;
        }
    }
    /* STOP retirement alone cannot prove the last payload was error-free. */
    result = settle_error(state, result);
    if (result != NX_ERROR_ARBITRATION) {
        command(0U);
    }
    return result;
}

static bool outside_controls(const nx_stm32f1_i2c_endpoint_t* endpoint,
                             const void* storage, size_t bytes) {
    return !nx_io_dispatch_overlap(storage, bytes, endpoint,
                                   sizeof(*endpoint)) &&
           !nx_io_dispatch_overlap(storage, bytes, endpoint->port,
                                   sizeof(*endpoint->port)) &&
           !nx_io_dispatch_overlap(storage, bytes, I2C1, sizeof(*I2C1)) &&
           !nx_io_dispatch_overlap(storage, bytes, GPIOB, sizeof(*GPIOB)) &&
           !nx_io_dispatch_overlap(storage, bytes, RCC, sizeof(*RCC)) &&
           !nx_io_dispatch_overlap(storage, bytes, AFIO, sizeof(*AFIO)) &&
           !nx_io_dispatch_overlap(storage, bytes, &nx_stm32f1_i2c_ops,
                                   sizeof(nx_stm32f1_i2c_ops)) &&
           !nx_io_dispatch_overlap(storage, bytes, &nx_stm32f1_i2c_endpoint_ops,
                                   sizeof(nx_stm32f1_i2c_endpoint_ops));
}

static nx_result_t check_storage(const nx_stm32f1_i2c_endpoint_t* endpoint,
                                 nx_i2c_message_t* messages, size_t count,
                                 size_t* moved) {
    if (count > NX_I2C_BOUNDED_MAX_MESSAGES) {
        return NX_ERROR_UNSUPPORTED;
    }
    const size_t bytes = sizeof(*messages) * count;
    if (!nx_io_dispatch_span(messages, bytes, _Alignof(nx_i2c_message_t)) ||
        !nx_io_dispatch_span(moved, sizeof(*moved), _Alignof(size_t)) ||
        !outside_controls(endpoint, moved, sizeof(*moved)) ||
        !outside_controls(endpoint, messages, bytes) ||
        nx_io_dispatch_overlap(moved, sizeof(*moved), messages, bytes)) {
        return NX_ERROR_INVALID;
    }
    const nx_i2c_request_t view = {.messages = messages, .count = count};
    nx_result_t result =
        nx_i2c_request_validate_limits(&view, &nx_i2c_bounded_limits);
    if (result != NX_SUCCESS) {
        return result;
    }
    for (size_t index = 0U; index < count; ++index) {
        const void* data = nx_i2c_message_data(&messages[index]);
        const size_t length = messages[index].length;
        if (!outside_controls(endpoint, data, length) ||
            nx_io_dispatch_overlap(moved, sizeof(*moved), data, length)) {
            return NX_ERROR_INVALID;
        }
    }
    return NX_SUCCESS;
}

static bool valid_endpoint(const nx_stm32f1_i2c_endpoint_t* endpoint) {
    return endpoint != NULL && endpoint->port != NULL &&
           ((endpoint->address_bits == 7U && endpoint->address >= 0x08U &&
             endpoint->address <= 0x77U) ||
            (endpoint->address_bits == 10U && endpoint->address <= 0x3ffU));
}

/** \brief Select the endpoint and leave ADDR for the common data phase.
 * \note RM0008 EV5/EV9 followed by a writer ADDR. A standalone 10-bit
 * read needs an internal repeated START. An already addressed same target
 * accepts the read header after the previous message's repeated START.
 */
static nx_result_t address_phase(const nx_stm32f1_i2c_endpoint_t* endpoint,
                                 const nx_i2c_message_t* message,
                                 bool already_selected, nx_time_us_t deadline,
                                 bool* awaiting_start) {
    const uint32_t mode = message->read && message->length == 2U
                              ? I2C_CR1_ACK | I2C_CR1_POS
                              : I2C_CR1_ACK;
    const uint32_t direction = message->read ? 1U : 0U;
    if (endpoint->address_bits == 7U) {
        command(mode);
        WRITE_REG(I2C1->DR, ((uint32_t)endpoint->address << 1U) | direction);
        return wait_event(endpoint->port, I2C_SR1_ADDR, deadline);
    }

    const uint32_t header = 0xf0U | (((uint32_t)endpoint->address >> 7U) & 6U);
    if (message->read && already_selected) {
        command(mode);
        WRITE_REG(I2C1->DR, header | 1U);
        return wait_event(endpoint->port, I2C_SR1_ADDR, deadline);
    }
    command(I2C_CR1_ACK);
    WRITE_REG(I2C1->DR, header);
    nx_result_t result = wait_event(endpoint->port, I2C_SR1_ADD10, deadline);
    if (result != NX_SUCCESS)
        return result;
    WRITE_REG(I2C1->DR, endpoint->address & 0xffU);
    result = wait_event(endpoint->port, I2C_SR1_ADDR, deadline);
    if (result != NX_SUCCESS || !message->read)
        return result;

    /* The preliminary EV6 was transmitter-side. Release it before START,
     * then configure ACK/POS after SB for the actual receiver EV6. */
    clear_address();
    *awaiting_start = true;
    command(I2C_CR1_START | I2C_CR1_ACK);
    result = wait_event(endpoint->port, I2C_SR1_SB, deadline);
    if (result != NX_SUCCESS)
        return result;
    *awaiting_start = false;
    command(mode);
    WRITE_REG(I2C1->DR, header | 1U);
    return wait_event(endpoint->port, I2C_SR1_ADDR, deadline);
}

static nx_result_t transaction(void* context, nx_i2c_message_t* messages,
                               size_t count, nx_time_us_t deadline,
                               size_t* moved) {
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    const nx_stm32f1_i2c_endpoint_t* endpoint = context;
    if (!valid_endpoint(endpoint)) {
        return NX_ERROR_INVALID;
    }
    nx_result_t result = check_storage(endpoint, messages, count, moved);
    if (result != NX_SUCCESS) {
        return result;
    }
    *moved = 0U;
    nx_stm32f1_i2c_t* state = endpoint->port;
    if ((state->effects & (LIVE | FAULT)) != LIVE) {
        return NX_ERROR_STATE;
    }
    if ((state->effects & ACTIVE) != 0U ||
        (READ_REG(I2C1->SR2) & I2C_SR2_BUSY) != 0U || !lines_high()) {
        return NX_ERROR_BUSY;
    }
    if (deadline == NX_DEADLINE_NEVER) {
        return NX_ERROR_UNSUPPORTED;
    }
    if (nx_deadline_expired(deadline, nx_time_now_us())) {
        return NX_ERROR_TIMEOUT;
    }

    state->effects |= ACTIVE;
    command(I2C_CR1_START);
    bool awaiting_start = true;
    for (size_t index = 0U; index < count; ++index) {
        result = wait_event(state, I2C_SR1_SB, deadline);
        if (result != NX_SUCCESS) {
            break;
        }
        awaiting_start = false;
        const nx_i2c_message_t* message = &messages[index];
        result = address_phase(endpoint, message, index != 0U, deadline,
                               &awaiting_start);
        if (result != NX_SUCCESS) {
            break;
        }
        const uint32_t end = index + 1U == count ? I2C_CR1_STOP : I2C_CR1_START;
        result = message->read
                     ? receive(state, message->buffer.rx, message->length, end,
                               deadline, moved)
                     : transmit(state, message->buffer.tx, message->length, end,
                                deadline, moved);
        if (result != NX_SUCCESS) {
            break;
        }
        awaiting_start = end == I2C_CR1_START;
    }
    result = settle(state, result, awaiting_start);
    state->effects &= (uint8_t)~ACTIVE;
    return result == NX_SUCCESS &&
                   nx_deadline_expired(deadline, nx_time_now_us())
               ? NX_ERROR_TIMEOUT
               : result;
}

static nx_result_t begin_recovery(nx_stm32f1_i2c_t* state) {
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (state == NULL || (state->effects & LIVE) == 0U) {
        return NX_ERROR_STATE;
    }
    if ((state->effects & ACTIVE) != 0U) {
        return NX_ERROR_BUSY;
    }
#if NX_F1_I2C_FILTER_RECOVERY
    if (!restore_filter_pads(state)) {
        return NX_ERROR_IO;
    }
#endif
    if ((state->effects & SCL_HELD) == 0U && !lines_high()) {
        return NX_ERROR_BUSY;
    }
    state->effects |= FAULT;
    return NX_SUCCESS;
}

static nx_result_t restore_controller(nx_stm32f1_i2c_t* state) {
    if (!local_reset(state) || !configure() ||
        (READ_REG(I2C1->SR2) & I2C_SR2_BUSY) != 0U || !lines_high()) {
        return NX_ERROR_IO;
    }
    state->effects &= (uint8_t)~FAULT;
    return NX_SUCCESS;
}

static nx_result_t recover(void* context) {
    nx_stm32f1_i2c_t* state = context;
    nx_result_t result = begin_recovery(state);
    return result == NX_SUCCESS ? restore_controller(state) : result;
}

#if NX_F1_I2C_FILTER_RECOVERY
/** \brief Allow the board pull-ups to settle within a finite edge window. */
static bool await_levels(uint32_t expected) {
    const nx_time_us_t started = nx_time_now_us();
    do {
        if ((READ_REG(GPIOB->IDR) & LINES) == expected) {
            return true;
        }
    } while (nx_time_now_us() - started < FILTER_EDGE_SETTLE_US);
    return false;
}

static bool set_levels(uint32_t released) {
    WRITE_REG(GPIOB->BSRR, released | ((LINES & ~released) << 16U));
    nx_arch_dsb();
    return await_levels(released);
}

/** \brief Apply ES096 §2.8.7 only on the explicitly exclusive bus. */
static bool unlock_analog_filter(nx_stm32f1_i2c_t* state) {
    WRITE_REG(I2C1->CR1, 0U);
    nx_arch_dsb();
    if (READ_REG(I2C1->CR1) != 0U) {
        return false;
    }
    state->effects |= FILTER_PADS;
    const bool changed = nx_stm32f1_pads_apply(&state->pads, PADS_OUTPUT_OD, 0U,
                                               LINES) == NX_SUCCESS &&
                         await_levels(LINES) && set_levels(SCL_PIN) &&
                         set_levels(0U) && set_levels(SCL_PIN) &&
                         set_levels(LINES);
    return restore_filter_pads(state) && changed;
}

static nx_result_t recover_exclusive(void* context) {
    nx_stm32f1_i2c_t* state = context;
    nx_result_t result = begin_recovery(state);
    if (result != NX_SUCCESS) {
        return result;
    }
    const uint32_t ownership = I2C_SR2_BUSY | I2C_SR2_MSL;
    if ((READ_REG(I2C1->SR2) & ownership) == I2C_SR2_BUSY &&
        (!release_scl(state) || !lines_high() ||
         !unlock_analog_filter(state))) {
        return NX_ERROR_IO;
    }
    return restore_controller(state);
}

const nx_i2c_ops_t nx_stm32f1_i2c_exclusive_ops = {.recover =
                                                       recover_exclusive};
#endif

static bool on_port(const void* context, const nx_i2c_port_t* port) {
    const nx_stm32f1_i2c_endpoint_t* endpoint = context;
    if (!valid_endpoint(endpoint) || port == NULL ||
        endpoint->port != port->context) {
        return false;
    }
#if NX_F1_I2C_FILTER_RECOVERY
    if (port->ops == &nx_stm32f1_i2c_exclusive_ops) {
        return true;
    }
#endif
    return port->ops == &nx_stm32f1_i2c_ops;
}

const nx_i2c_ops_t nx_stm32f1_i2c_ops = {.recover = recover};
const nx_i2c_endpoint_ops_t nx_stm32f1_i2c_endpoint_ops = {
    .transaction = transaction,
    .on_port = on_port,
};
