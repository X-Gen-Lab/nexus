/**
 * \file            target.c
 * \brief           Finite single-address GD32F470 I2C0 target
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/i2c/target.h"
#include "dispatch_checks.h"
#include "drivers/i2c/instance.h"
#include "gd32f4xx_i2c.h"
#include "gd32f4xx_provider.h"
#include "nexus/arch/arch.h"

#if !defined(GD32F470)
#error "I2C0 target is reviewed only for GD32F470"
#endif
_Static_assert(I2C0_EV_IRQn == 31 && I2C0_ER_IRQn == 32,
               "GD32F470 I2C0 event and error vectors");

#define CLOCK_MHZ   16U
#define TARGET_CTL  (I2C_CTL0_I2CEN | I2C_CTL0_ACKEN)
#define TARGET_IRQS (I2C_CTL1_EVIE | I2C_CTL1_ERRIE)
#if defined(NX_GD32_I2C_TARGET_TX)
#define DIRECTION  NX_I2C_TARGET_TRANSMIT
#define CTL1_ARMED (CLOCK_MHZ | TARGET_IRQS)
#else
#define DIRECTION  NX_I2C_TARGET_RECEIVE
#define CTL1_ARMED (CLOCK_MHZ | TARGET_IRQS | I2C_CTL1_BUFIE)
#endif

#ifndef TARGET_RAM_BEGIN
extern const uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
extern const uint8_t __nx_flash_start[], __nx_flash_image_load_end[];
#define TARGET_RAM_BEGIN   ((uintptr_t)__nx_primary_region_start)
#define TARGET_RAM_END     ((uintptr_t)__nx_primary_region_end)
#define TARGET_FLASH_BEGIN ((uintptr_t)__nx_flash_start)
#define TARGET_FLASH_END   ((uintptr_t)__nx_flash_image_load_end)
#endif

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_irq_is_masked() &&
           !nx_arch_in_isr();
}

static bool vector_idle(IRQn_Type vector) {
    return !NVIC_GetEnableIRQ(vector) && !NVIC_GetPendingIRQ(vector) &&
           !NVIC_GetActive(vector);
}

static bool vectors_idle(void) {
    return vector_idle(I2C0_EV_IRQn) && vector_idle(I2C0_ER_IRQn);
}

static bool gate_live(void) {
    return (RCU_APB1EN & RCU_APB1EN_I2C0EN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_I2C0RST) == 0U;
}

/** \brief Interrupt sources and ACK are withdrawn before any release. */
static bool withdraw(void) {
    NVIC_DisableIRQ(I2C0_EV_IRQn);
    NVIC_DisableIRQ(I2C0_ER_IRQn);
    nx_arch_dsb();
    nx_arch_isb();
    if (!gate_live() || !nx_gd32_i2c_reset() || I2C_SADDR0(I2C0) != 0U ||
        I2C_SADDR1(I2C0) != 0U || I2C_FCTL(I2C0) != 0U)
        return false;
    NVIC_ClearPendingIRQ(I2C0_EV_IRQn);
    NVIC_ClearPendingIRQ(I2C0_ER_IRQn);
    nx_arch_dsb();
    return vectors_idle();
}

nx_result_t nx_gd32_i2c_target_admit(nx_gd32_i2c_target_t* state, uint32_t pclk,
                                     uint32_t rate, uint32_t address) {
    if (!state || address < 8U || address > 119U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->vectors_owned || !vectors_idle())
        return NX_ERROR_BUSY;
    if (state->generation == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    return nx_gd32_i2c_admit(&state->bus, pclk, rate);
}

nx_result_t nx_gd32_i2c_target_prepare(nx_gd32_i2c_target_t* state,
                                       uint32_t pclk, uint32_t rate,
                                       uint32_t address) {
    nx_result_t result = nx_gd32_i2c_target_admit(state, pclk, rate, address);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;

    result = nx_gd32_i2c_claim(&state->bus, pclk, rate);
    if (result != NX_SUCCESS)
        return result;
    state->event_priority = (uint8_t)NVIC_GetPriority(I2C0_EV_IRQn);
    state->error_priority = (uint8_t)NVIC_GetPriority(I2C0_ER_IRQn);
    state->vectors_owned = true;
    NVIC_SetPriority(I2C0_EV_IRQn, 0U);
    NVIC_SetPriority(I2C0_ER_IRQn, 0U);
    if (NVIC_GetPriority(I2C0_EV_IRQn) != 0U ||
        NVIC_GetPriority(I2C0_ER_IRQn) != 0U || !withdraw())
        return NX_ERROR_IO;
    ++state->generation;
    state->address = (uint8_t)address;
    state->closing = false;
    return NX_SUCCESS;
}

static bool live(const nx_gd32_i2c_target_t* state) {
    return state && state->address && nx_gd32_system_ready() &&
           nx_gd32_i2c_route_ready();
}

/** \brief Only linked primary SRAM is mutable through this owner. */
static bool independent(const nx_gd32_i2c_target_t* state, const void* pointer,
                        size_t bytes, size_t alignment, bool writable) {
    if (!nx_io_dispatch_span(pointer, bytes, alignment) ||
        nx_io_dispatch_overlap(pointer, bytes, state, sizeof(*state)))
        return false;
    const uintptr_t first = (uintptr_t)pointer;
    const uintptr_t last = first + bytes;
    return (first >= TARGET_RAM_BEGIN && last <= TARGET_RAM_END) ||
           (!writable && first >= TARGET_FLASH_BEGIN &&
            last <= TARGET_FLASH_END);
}

static bool request_shape(const nx_gd32_i2c_target_t* state,
                          const nx_i2c_target_request_t* request,
                          const uint8_t* rx, size_t rx_bytes, const uint8_t* tx,
                          size_t tx_bytes) {
#if defined(NX_GD32_I2C_TARGET_TX)
    if (rx || rx_bytes)
        return false;
    const uint8_t* payload = tx;
    size_t bytes = tx_bytes;
#else
    if (tx || tx_bytes)
        return false;
    const uint8_t* payload = rx;
    size_t bytes = rx_bytes;
#endif
    return bytes != 0U && bytes <= NX_I2C_TARGET_MAX_BYTES &&
           independent(state, request, sizeof(*request),
                       _Alignof(nx_i2c_target_request_t), true) &&
           independent(state, payload, bytes, 1U,
                       DIRECTION == NX_I2C_TARGET_RECEIVE) &&
           !nx_io_dispatch_overlap(request, sizeof(*request), payload, bytes);
}

static nx_result_t
prepare_request(void* context, nx_i2c_target_request_t* request, uint8_t* rx,
                size_t rx_bytes, const uint8_t* tx, size_t tx_bytes,
                nx_i2c_target_direction_t direction, nx_time_us_t deadline) {
    nx_gd32_i2c_target_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!live(state) || state->closing)
        return NX_ERROR_STATE;
    if (state->active)
        return NX_ERROR_BUSY;
    if (direction != DIRECTION)
        return NX_ERROR_UNSUPPORTED;
    if (deadline == NX_DEADLINE_NEVER ||
        !request_shape(state, request, rx, rx_bytes, tx, tx_bytes))
        return NX_ERROR_INVALID;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    nx_result_t result = nx_request_prepare(&request->base, deadline);
    if (result != NX_SUCCESS)
        return result;
    request->owner = state;
    request->generation = state->generation;
    request->time_epoch = state->generation;
    request->rx = rx;
    request->rx_capacity = rx_bytes;
    request->tx = tx;
    request->tx_length = tx_bytes;
    request->direction = direction;
    request->rx_received = request->tx_completed = 0U;
    request->faults = request->matched_address = request->address_phases = 0U;
    return NX_SUCCESS;
}

/** \brief First terminal outcome wins and ACK is masked immediately. */
static void finish(nx_gd32_i2c_target_t* state, nx_result_t result) {
    if (state->terminal != NX_ERROR_BUSY)
        return;
    state->terminal = result;
    (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
    if (gate_live()) {
        I2C_CTL1(I2C0) = CLOCK_MHZ;
        /* UM 20.4.6: STAT0 read followed by CTL0 write clears STPDET. */
        (void)I2C_STAT0(I2C0);
        I2C_CTL0(I2C0) = I2C_CTL0_I2CEN;
        nx_arch_dsb();
    }
}

static bool cold(void) {
    return I2C_CTL0(I2C0) == 0U && I2C_CTL1(I2C0) == 0U &&
           I2C_FCTL(I2C0) == 0U && I2C_SADDR0(I2C0) == 0U &&
           I2C_SADDR1(I2C0) == 0U && vectors_idle() &&
           NVIC_GetPriority(I2C0_EV_IRQn) == 0U &&
           NVIC_GetPriority(I2C0_ER_IRQn) == 0U && nx_gd32_i2c_lines_high();
}

/** \brief With IRQ delivery excluded, enable address ACK last. */
static bool arm(uint8_t address) {
    const uint32_t primary = (uint32_t)address << 1U;
    I2C_CTL1(I2C0) = CLOCK_MHZ;
    i2c_mode_addr_config(I2C0, I2C_I2CMODE_ENABLE, I2C_ADDFORMAT_7BITS,
                         primary);
    i2c_enable(I2C0);
    if (I2C_SADDR0(I2C0) != primary || I2C_CTL1(I2C0) != CLOCK_MHZ ||
        I2C_CTL0(I2C0) != I2C_CTL0_I2CEN)
        return false;
    NVIC_EnableIRQ(I2C0_EV_IRQn);
    NVIC_EnableIRQ(I2C0_ER_IRQn);
    I2C_CTL1(I2C0) = CTL1_ARMED;
    nx_arch_dsb();
    if (I2C_CTL1(I2C0) != CTL1_ARMED || !NVIC_GetEnableIRQ(I2C0_EV_IRQn) ||
        !NVIC_GetEnableIRQ(I2C0_ER_IRQn))
        return false;
    i2c_ack_config(I2C0, I2C_ACK_ENABLE);
    nx_arch_dsb();
    return I2C_CTL0(I2C0) == TARGET_CTL;
}

static nx_result_t submit(void* context, nx_i2c_target_request_t* request) {
    nx_gd32_i2c_target_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!live(state) || state->closing)
        return NX_ERROR_STATE;
    if (state->active)
        return NX_ERROR_BUSY;
    if (!independent(state, request, sizeof(*request),
                     _Alignof(nx_i2c_target_request_t), true))
        return NX_ERROR_INVALID;
    if (request->owner != state || request->generation != state->generation ||
        request->time_epoch != state->generation)
        return NX_ERROR_STATE;
    if (request->direction != DIRECTION ||
        !request_shape(state, request, request->rx, request->rx_capacity,
                       request->tx, request->tx_length) ||
        request->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;

    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_ERROR_STATE;
    if (live(state)) {
        result = NX_ERROR_BUSY;
        if (cold()) {
            result = NX_ERROR_TIMEOUT;
            if (!nx_deadline_expired(request->base.deadline, nx_time_now_us()))
                result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
            if (result == NX_SUCCESS) {
                state->active = request;
                state->terminal = NX_ERROR_BUSY;
                state->count = 0U;
                state->faults = 0U;
                state->matched = false;
                if (!arm(state->address))
                    finish(state, NX_ERROR_IO);
            }
        }
    }
    nx_arch_irq_restore(saved);
    return result;
}

static void protocol_error(nx_gd32_i2c_target_t* state) {
    state->faults |= NX_I2C_TARGET_PROTOCOL_ERROR;
    finish(state, NX_ERROR_IO);
}

#if defined(NX_GD32_I2C_TARGET_TX)
/** \brief No TBE prefetch. BTC holds SCL and proves the one-byte pipeline. */
static void data_irq(nx_gd32_i2c_target_t* state, uint32_t status) {
    const nx_i2c_target_request_t* request = state->active;
    const bool nack = (status & I2C_STAT0_AERR) != 0U;
    if (!state->matched || (status & I2C_STAT0_RBNE) ||
        ((status & I2C_STAT0_STPDET) && !nack)) {
        protocol_error(state);
        return;
    }
    if (!nack && !(status & I2C_STAT0_BTC))
        return;
    if (!nack && !(status & I2C_STAT0_TBE)) {
        protocol_error(state);
        return;
    }

    const bool complete = ++state->count == request->tx_length;
    if (nack && complete)
        finish(state, NX_SUCCESS);
    else if (nack || complete)
        protocol_error(state);
    else
        i2c_data_transmit(I2C0, request->tx[state->count]);
}
#else
static void data_irq(nx_gd32_i2c_target_t* state, uint32_t status) {
    if (!state->matched || (status & (I2C_STAT0_TBE | I2C_STAT0_AERR)) != 0U ||
        ((status & I2C_STAT0_BTC) && !(status & I2C_STAT0_RBNE))) {
        protocol_error(state);
        return;
    }
    /* UM 20.4.6: BTC with RBNE means the shift register holds a second byte. */
    const unsigned bytes = (status & I2C_STAT0_BTC) ? 2U
                           : (status & I2C_STAT0_RBNE) ? 1U
                                                       : 0U;
    for (unsigned index = 0U; index < bytes; ++index) {
        if (state->count == state->active->rx_capacity) {
            state->faults |= NX_I2C_TARGET_OVERRUN;
            finish(state, NX_ERROR_OVERFLOW);
            return;
        }
        if (!(I2C_STAT0(I2C0) & I2C_STAT0_RBNE)) {
            protocol_error(state);
            return;
        }
        state->active->rx[state->count++] = i2c_data_receive(I2C0);
    }
    if (status & I2C_STAT0_STPDET)
        finish(state, NX_SUCCESS);
}
#endif

void nx_gd32_i2c_target_irq(nx_gd32_i2c_target_t* state) {
    if (!state || !state->active || state->terminal != NX_ERROR_BUSY)
        return;
    if (!live(state) || I2C_CTL0(I2C0) != TARGET_CTL ||
        I2C_CTL1(I2C0) != CTL1_ARMED) {
        finish(state, NX_ERROR_IO);
        return;
    }
    if (nx_deadline_expired(state->active->base.deadline, nx_time_now_us())) {
        finish(state, NX_ERROR_TIMEOUT);
        return;
    }
    const uint32_t status = I2C_STAT0(I2C0);
    const uint32_t faults =
        ((status & I2C_STAT0_BERR) ? NX_I2C_TARGET_BUS_ERROR : 0U) |
        ((status & I2C_STAT0_LOSTARB) ? NX_I2C_TARGET_ARBITRATION : 0U) |
        ((status & I2C_STAT0_OUERR) ? NX_I2C_TARGET_OVERRUN : 0U) |
        ((status & I2C_STAT0_PECERR) ? NX_I2C_TARGET_PEC_ERROR : 0U) |
        ((status & I2C_STAT0_SMBTO) ? NX_I2C_TARGET_CLOCK_TIMEOUT : 0U);
    if (faults) {
        state->faults |= faults;
        finish(state, NX_ERROR_IO);
        return;
    }
    if (status & I2C_STAT0_ADDSEND) {
        /* UM 20.3.5: reading STAT1 after STAT0 releases the address stall. */
        const bool transmitting = (I2C_STAT1(I2C0) & I2C_STAT1_TR) != 0U;
        if (state->matched ||
            transmitting != (DIRECTION == NX_I2C_TARGET_TRANSMIT) ||
            (status & (I2C_STAT0_RBNE | I2C_STAT0_BTC | I2C_STAT0_AERR |
                       I2C_STAT0_STPDET))) {
            protocol_error(state);
            return;
        }
        state->matched = true;
#if defined(NX_GD32_I2C_TARGET_TX)
        i2c_data_transmit(I2C0, state->active->tx[0]);
#endif
        return;
    }
    const uint32_t events =
        I2C_STAT0_RBNE | I2C_STAT0_BTC | I2C_STAT0_AERR | I2C_STAT0_STPDET;
    if (status & events)
        data_irq(state, status);
}

/** \brief Publish only after the hardware and both vectors release references.
 */
static void service(void* context) {
    nx_gd32_i2c_target_t* state = context;
    if (!task() || !state || !state->active)
        return;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!live(state))
        finish(state, NX_ERROR_IO);
    else if (nx_deadline_expired(state->active->base.deadline,
                                 nx_time_now_us()))
        finish(state, NX_ERROR_TIMEOUT);
    if (state->terminal != NX_ERROR_BUSY) {
        nx_i2c_target_request_t* request = state->active;
        if (withdraw()) {
            nx_result_t result = state->terminal;
            if (result == NX_SUCCESS) {
                if (!live(state))
                    result = NX_ERROR_IO;
                else if (nx_deadline_expired(request->base.deadline,
                                             nx_time_now_us()))
                    result = NX_ERROR_TIMEOUT;
            }
#if defined(NX_GD32_I2C_TARGET_TX)
            request->tx_completed = state->count;
#else
            request->rx_received = state->count;
#endif
            request->faults = state->faults;
            request->matched_address = state->matched ? state->address : 0U;
            request->address_phases = state->matched ? 1U : 0U;
            state->active = NULL;
            nx_request_settle(&request->base, result, state->count);
        } else {
            (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        }
    }
    nx_arch_irq_restore(saved);
}

static nx_result_t cancel(void* context, nx_i2c_target_request_t* request) {
    nx_gd32_i2c_target_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!state || !request || state->active != request)
        return NX_ERROR_STATE;
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    finish(state, NX_ERROR_CANCELLED);
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    nx_gd32_i2c_target_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!state || !state->address)
        return NX_ERROR_STATE;
    state->closing = true;
    if (state->active) {
        (void)cancel(state, state->active);
        service(state);
    }
    if (state->active)
        return NX_ERROR_BUSY;
    return withdraw() ? NX_SUCCESS : NX_ERROR_IO;
}

static nx_result_t recover(void* context) {
    nx_gd32_i2c_target_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!live(state) || state->closing)
        return NX_ERROR_STATE;
    if (state->active)
        return NX_ERROR_BUSY;
    if (state->generation == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    if (!withdraw())
        return NX_ERROR_IO;
    ++state->generation;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_i2c_target_close(nx_gd32_i2c_target_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->address) {
        nx_result_t result = stop(state);
        if (result != NX_SUCCESS)
            return result;
        state->address = 0U;
    }
    if (state->vectors_owned) {
        if (!withdraw())
            return NX_ERROR_IO;
        NVIC_SetPriority(I2C0_EV_IRQn, state->event_priority);
        NVIC_SetPriority(I2C0_ER_IRQn, state->error_priority);
        if (NVIC_GetPriority(I2C0_EV_IRQn) != state->event_priority ||
            NVIC_GetPriority(I2C0_ER_IRQn) != state->error_priority)
            return NX_ERROR_IO;
        state->vectors_owned = false;
    }
    return nx_gd32_i2c_close(&state->bus);
}

const nx_i2c_target_ops_t nx_gd32_i2c_target_ops = {
    .prepare = prepare_request,
    .submit = submit,
    .cancel = cancel,
    .service = service,
    .stop = stop,
    .recover = recover,
};
