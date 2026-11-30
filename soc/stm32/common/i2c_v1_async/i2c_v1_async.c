/**
 * \file            i2c_v1_async.c
 * \brief           Bounded V1 message IRQ/DMA, receive windows and wire drain
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "i2c_v1_async.h"
#include "nexus/arch/arch.h"
#ifdef NX_I2C_V1_PORT_HEADER
#include NX_I2C_V1_PORT_HEADER
#endif
#ifndef NX_I2C_V1_DMA_ACK
#define NX_I2C_V1_DMA_ACK(clear, mask) (*(clear) = (uint32_t)(mask))
#endif

/* The SDK wrapper asserts every layout and mask before using this
 * algorithm. There is no per-byte virtual register access in firmware. */
_Static_assert(NX_I2C_BOUNDED_MAX_MESSAGES <= UINT8_MAX &&
                   NX_I2C_BOUNDED_MAX_MESSAGE_BYTES <= UINT16_MAX &&
                   NX_I2C_BOUNDED_MAX_MESSAGES *
                           NX_I2C_BOUNDED_MAX_MESSAGE_BYTES <=
                       UINT16_MAX,
               "bounded I2C controller indices fit their exact storage");

#define CTL0        0U
#define CTL1        1U
#define ADDR0       2U
#define DATA        4U
#define STAT0       5U
#define STAT1       6U
#define CKCFG       7U
#define RT          8U
#define ENABLE      (UINT32_C(1) << 0U)
#define START       (UINT32_C(1) << 8U)
#define STOP        (UINT32_C(1) << 9U)
#define ACK         (UINT32_C(1) << 10U)
#define POS         (UINT32_C(1) << 11U)
#define ERROR_IRQ   (UINT32_C(1) << 8U)
#define EVENT_IRQ   (UINT32_C(1) << 9U)
#define BUFFER_IRQ  (UINT32_C(1) << 10U)
#define DMA_ON      (UINT32_C(1) << 11U)
#define DMA_LAST    (UINT32_C(1) << 12U)
#define SB          (UINT32_C(1) << 0U)
#define ADDRESS     (UINT32_C(1) << 1U)
#define BTF         (UINT32_C(1) << 2U)
#define ADD10       (UINT32_C(1) << 3U)
#define RXNE        (UINT32_C(1) << 6U)
#define TXE         (UINT32_C(1) << 7U)
#define BUS_ERROR   (UINT32_C(1) << 8U)
#define ARBITRATION (UINT32_C(1) << 9U)
#define NACK        (UINT32_C(1) << 10U)
#define OVERRUN     (UINT32_C(1) << 11U)
#define MASTER      (UINT32_C(1) << 0U)
#define BUS_BUSY    (UINT32_C(1) << 1U)
#define DMA_ENABLE  UINT32_C(1)
#if defined(NX_I2C_V1_FIXED_CHANNEL)
#define DMA_IRQS     UINT32_C(0xE)
#define DMA_FLAGS    UINT32_C(0xE)
#define DMA_ERRORS   UINT32_C(0x8)
#define DMA_COMPLETE UINT32_C(0x2)
#else
#define DMA_IRQS     UINT32_C(0x1E)
#define DMA_FLAGS    UINT32_C(0x3D)
#define DMA_ERRORS   UINT32_C(0x0D)
#define DMA_COMPLETE UINT32_C(0x20)
#endif

#ifndef NX_I2C_V1_REGISTER_BYTES
#define NX_I2C_V1_REGISTER_BYTES (9U * sizeof(uint32_t))
#endif

#ifndef NX_I2C_V1_READ_DATA
#define NX_I2C_V1_READ_DATA(state) ((uint8_t)(state)->registers[DATA])
#endif
#ifndef NX_I2C_V1_WRITE_DATA
#define NX_I2C_V1_WRITE_DATA(state, value) ((state)->registers[DATA] = (value))
#endif
#ifndef NX_I2C_V1_LINES_HIGH
#define NX_I2C_V1_LINES_HIGH(state) nx_i2c_v1_lines_high((state)->lines)
#endif
#ifndef NX_I2C_V1_ADDRESS_CLEARED
#define NX_I2C_V1_ADDRESS_CLEARED(state) ((void)(state))
#endif
#ifndef NX_I2C_V1_DMA_DISABLE
#define NX_I2C_V1_DMA_DISABLE(control, mask) (*(control) &= ~(uint32_t)(mask))
#endif

/** \brief Cold selected engines must not alias or lack reviewed register facts.
 */
static bool engine_valid(const nx_i2c_v1_dma_engine_t* engine) {
    return engine->control != NULL && engine->count != NULL &&
           engine->peripheral != NULL && engine->memory != NULL &&
           engine->flags != NULL && engine->clear != NULL &&
#if defined(NX_I2C_V1_FIXED_CHANNEL)
           engine->fifo == NULL && engine->flag_shift <= 28U &&
           engine->flag_shift % 4U == 0U &&
#else
           engine->fifo != NULL && engine->flag_shift <= 26U &&
#endif
           (engine->configuration & DMA_ENABLE) == 0U;
}

/** \brief Physical DATA/count/control addresses remain hardware metadata. */
static bool engine_storage(const nx_i2c_v1_dma_engine_t* engine,
                           const void* storage, size_t bytes) {
    const volatile uint32_t* registers[] = {
        engine->control, engine->count, engine->peripheral, engine->memory,
        engine->fifo,    engine->flags, engine->clear};
    for (size_t index = 0U; index < sizeof(registers) / sizeof(registers[0]);
         ++index) {
        if (registers[index] != NULL &&
            !nx_i2c_v1_storage_outside(storage, bytes,
                                       (const void*)(uintptr_t)registers[index],
                                       sizeof(*registers[index])))
            return false;
    }
    return true;
}

/** \brief Admission is pure; known metadata spans never become payloads. */
static bool storage_separate(const nx_i2c_v1_endpoint_t* endpoint,
                             const void* storage, size_t bytes) {
    const nx_i2c_v1_state_t* state = endpoint->port;
    if (!nx_i2c_v1_storage_outside(storage, bytes, state, sizeof(*state)) ||
        !nx_i2c_v1_storage_outside(storage, bytes, endpoint,
                                   sizeof(*endpoint)) ||
        !nx_i2c_v1_storage_outside(storage, bytes, &nx_i2c_v1_async_ops,
                                   sizeof(nx_i2c_v1_async_ops)) ||
        !nx_i2c_v1_storage_outside(storage, bytes,
                                   &nx_i2c_v1_async_endpoint_ops,
                                   sizeof(nx_i2c_v1_async_endpoint_ops)) ||
        !nx_i2c_v1_storage_outside(storage, bytes,
                                   (const void*)(uintptr_t)state->registers,
                                   NX_I2C_V1_REGISTER_BYTES) ||
        !nx_i2c_v1_lines_outside(state->lines, storage, bytes) ||
        (state->wake != NULL &&
         !nx_i2c_v1_storage_outside(storage, bytes, state->wake,
                                    sizeof(*state->wake))))
        return false;
    if (state->dma == NULL)
        return true;
    const nx_i2c_v1_dma_t* dma = state->dma;
    if (dma->region_count == 0U ||
        dma->region_count > SIZE_MAX / sizeof(*dma->regions) ||
        !nx_i2c_v1_storage_outside(storage, bytes, dma, sizeof(*dma)) ||
        !nx_i2c_v1_storage_outside(storage, bytes, dma->regions,
                                   dma->region_count * sizeof(*dma->regions)))
        return false;
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    return engine_storage(nx_i2c_v1_fixed_engine(dma), storage, bytes);
#else
    return engine_storage(&dma->tx, storage, bytes) &&
           engine_storage(&dma->rx, storage, bytes);
#endif
}

/** \brief Withdrawal is bounded; failure to clear EN retains the whole loan. */
static void detach_engine(const nx_i2c_v1_dma_engine_t* engine) {
    NX_I2C_V1_DMA_DISABLE(engine->control, DMA_ENABLE | DMA_IRQS);
    nx_arch_dsb();
    NX_I2C_V1_DMA_ACK(engine->clear, DMA_FLAGS << engine->flag_shift);
}

/** \brief Withdraw the selected DMA publishers without touching other lanes. */
static void detach_dma(const nx_i2c_v1_dma_t* dma) {
    if (dma == NULL)
        return;
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    detach_engine(nx_i2c_v1_fixed_engine(dma));
#else
    detach_engine(&dma->tx);
    detach_engine(&dma->rx);
#endif
}

static bool dma_idle(const nx_i2c_v1_dma_t* dma, uint32_t mask) {
    if (dma == NULL)
        return true;
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    return (*nx_i2c_v1_fixed_engine(dma)->control & mask) == 0U;
#else
    return ((*dma->tx.control | *dma->rx.control) & mask) == 0U;
#endif
}

/** \brief Only local master ownership and STOP establish local wire release. */
static bool wire_idle(const nx_i2c_v1_state_t* state) {
    return (state->registers[CTL0] & (START | STOP)) == 0U &&
           (state->registers[STAT1] & MASTER) == 0U;
}

/** \brief Reading STAT0 then STAT1 opens the precisely prepared ACK window.
 * \note The reviewed F1/F4 LL helper adds a volatile stack temporary. Keep
 * these two ordered peripheral reads without the extra stack accesses.
 */
static void clear_address(nx_i2c_v1_state_t* state) {
    (void)state->registers[STAT0];
    (void)state->registers[STAT1];
    NX_I2C_V1_ADDRESS_CLEARED(state);
}

/** \brief Request an end only while this controller still owns the wire. */
static void end_message(nx_i2c_v1_state_t* state) {
    state->registers[CTL0] |=
        state->message + 1U < state->active->count ? START : STOP;
}

/** \brief Latch failure and withdraw sources before the later drain proof. */
static void begin_drain(nx_i2c_v1_state_t* state, nx_result_t result) {
    if (state->phase == NX_I2C_V1_DRAIN) {
        if (state->terminal == NX_SUCCESS && result != NX_SUCCESS) {
            state->terminal = result;
            state->faulted = true;
        }
        return;
    }
    bool reset_start = false;
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    /* ES096 2.8.4. A failed START cannot be repaired by an ordinary STOP. */
    bool awaiting_start = state->phase == NX_I2C_V1_START;
#if defined(NX_I2C_V1_F1_IRQ_READ)
    awaiting_start |= state->phase == NX_I2C_V1_TEN_READ_START;
    reset_start = state->scl_held;
#endif
    reset_start |= result != NX_SUCCESS && result != NX_ERROR_ARBITRATION &&
                   (awaiting_start || (state->registers[CTL0] & START) != 0U);
#endif
    state->terminal = result;
#if defined(NX_STM32F1_I2C_DMA_READ)
    /* An aborted receiver must stop acknowledging further data. */
    if (result != NX_SUCCESS && state->dma != NULL &&
        state->dma->rx.control != NULL)
        state->registers[CTL0] &= ~ACK;
#endif
    /* Any abort can leave receive pipeline/status residue. A later request
     * requires explicit local recovery, never an implicit replay or reset. */
    state->faulted = result != NX_SUCCESS;
    state->phase = NX_I2C_V1_DRAIN;
    state->registers[CTL1] &=
        ~(ERROR_IRQ | EVENT_IRQ | BUFFER_IRQ | DMA_ON | DMA_LAST);
    detach_dma(state->dma);
    /* ARLO releases master ownership to another controller; never inject STOP
     * into that transaction. Successful receive already placed its sole STOP.
     */
    if (!reset_start && result != NX_ERROR_ARBITRATION &&
        (state->registers[STAT1] & MASTER) != 0U &&
        (state->registers[CTL0] & STOP) == 0U) {
        state->registers[CTL0] &= ~START;
        state->registers[CTL0] |= STOP;
    }
    if (reset_start ||
        nx_deadline_finite_after(nx_time_now_us(), 1000U,
                                 &state->drain_deadline) != NX_SUCCESS) {
        /* An exhausted grace quarantines; it never releases an owned wire. */
        state->drain_deadline = 0U;
    }
    (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
    if (state->ack_irqs != NULL) {
        state->ack_irqs(state);
    }
}

/** \brief DMA hardware is programmed before START, peripheral requests later.
 */
static void prepare_message(nx_i2c_v1_state_t* state) {
    state->index = 0U;
    state->phase = NX_I2C_V1_START;
#if defined(NX_I2C_V1_F1_IRQ_READ)
    /* The only ten-bit continuation is a read of the acknowledged address.
     * Its repeated START needs just the read header (RM0008 26.3.3). */
    if (state->address_bits == 10U && state->message == 1U) {
        state->phase = NX_I2C_V1_TEN_READ_START;
    }
#endif
    if (state->dma != NULL) {
        const nx_i2c_message_t* message =
            &state->active->messages[state->message];
        const nx_i2c_v1_dma_engine_t* engine =
            message->read ? &state->dma->rx : &state->dma->tx;
        NX_I2C_V1_DMA_ACK(engine->clear, DMA_FLAGS << engine->flag_shift);
        *engine->peripheral = (uint32_t)(uintptr_t)&state->registers[DATA];
        *engine->memory = (uint32_t)(uintptr_t)nx_i2c_message_data(message);
        *engine->count = (uint32_t)message->length;
#if !defined(NX_I2C_V1_FIXED_CHANNEL)
        *engine->fifo = 0U;
#endif
        *engine->control = engine->configuration;
        nx_arch_dmb();
        *engine->control |= DMA_ENABLE;
    }
    state->registers[CTL1] = state->peripheral_mhz | ERROR_IRQ | EVENT_IRQ;
    /* A preceding receive/transmit tail already requested its repeated START.
     * Do not write CR1 again: hardware may have completed it while retiring
     * the old DATA or DMA publisher. ACK/POS change only after observed SB. */
}

/** \brief Full message prefixes are reported only after protocol completion. */
static void next_message(nx_i2c_v1_state_t* state) {
    if (state->message + 1U == state->active->count) {
        begin_drain(state, NX_SUCCESS);
        return;
    }
    ++state->message;
    prepare_message(state);
}

#if defined(NX_I2C_V1_F1_IRQ_READ)
/** \brief Publish pad ownership before attempting the electrical SCL hold. */
static bool f1_hold_scl(nx_i2c_v1_state_t* state) {
    state->scl_held = true;
    if (nx_stm32f1_i2c_scl_hold()) {
        return true;
    }
    begin_drain(state, NX_ERROR_IO);
    return false;
}

/** \brief A failed pad transition remains a local-reset responsibility. */
static bool f1_release_scl(nx_i2c_v1_state_t* state) {
    if (!nx_stm32f1_i2c_scl_release()) {
        begin_drain(state, NX_ERROR_IO);
        return false;
    }
    state->scl_held = false;
    return true;
}

/** \brief ES096 2.8.1 holds SCL between ADDR and the following command. */
static void f1_receive_address(nx_i2c_v1_state_t* state, size_t length) {
    if (length > 2U) {
        clear_address(state);
        state->phase = NX_I2C_V1_READ;
        return;
    }
    if (!f1_hold_scl(state)) {
        return;
    }
    clear_address(state);
    /* A final one-byte message needs STOP. Two bytes clear ACK while POS
     * still selects the second byte, after ADDR and before releasing SCL. */
    state->registers[CTL0] = ENABLE | (length == 1U ? STOP : POS);
    if (f1_release_scl(state)) {
        state->phase = length == 1U ? NX_I2C_V1_READ_ONE : NX_I2C_V1_READ_TWO;
        if (length == 1U) {
            state->registers[CTL1] |= BUFFER_IRQ;
        }
    }
}

/** \brief Count each DATA access while the accepted buffer remains borrowed. */
static void f1_read_data(nx_i2c_v1_state_t* state, uint8_t* buffer) {
    buffer[state->index++] = NX_I2C_V1_READ_DATA(state);
    ++state->transferred;
}

/** \brief ES096 2.8.2 protects the final DATA/STOP ordering. */
static void f1_receive_btf(nx_i2c_v1_state_t* state, uint8_t* buffer,
                           size_t remaining) {
    if (remaining > 3U) {
        /* BTF stretches SCL even if the IRQ cannot service RXNE in time. */
        f1_read_data(state, buffer);
        return;
    }
    if (remaining == 3U) {
        state->registers[CTL0] = ENABLE;
    }
    if (!f1_hold_scl(state)) {
        return;
    }
    if (remaining == 3U) {
        f1_read_data(state, buffer);
    }
    state->registers[CTL0] = ENABLE | STOP | (remaining == 2U ? POS : 0U);
    f1_read_data(state, buffer);
    if (f1_release_scl(state)) {
        state->phase = NX_I2C_V1_READ_ONE;
        state->registers[CTL1] |= BUFFER_IRQ;
    }
}
#endif

/** \brief Admission checks all messages and domains before MMIO or reference.
 */
static nx_result_t start(void* context, nx_i2c_request_t* request,
                         bool admitted) {
    nx_i2c_v1_endpoint_t* endpoint = context;
    if (endpoint == NULL || endpoint->port == NULL ||
        !nx_i2c_v1_address_valid(endpoint->address, endpoint->address_bits)) {
        return NX_ERROR_INVALID;
    }
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        return NX_ERROR_CONTEXT;
    }
    nx_result_t result =
        nx_i2c_request_validate_limits(request, &nx_i2c_bounded_limits);
    if (result != NX_SUCCESS) {
        return result;
    }
    nx_i2c_v1_state_t* state = endpoint->port;
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    if (state->dma != NULL) {
        const bool receive = state->dma->rx.control != NULL;
        const nx_i2c_message_t* message = &request->messages[0];
        if (endpoint->address_bits != 7U || request->count != 1U ||
            message->read != receive || (receive && message->length < 3U))
            return NX_ERROR_UNSUPPORTED;
    }
#endif
#if defined(NX_I2C_V1_F1_WRITE_ONLY)
    if (endpoint->address_bits != 7U)
        return NX_ERROR_UNSUPPORTED;
    for (size_t index = 0U; index < request->count; ++index) {
        if (request->messages[index].read)
            return NX_ERROR_UNSUPPORTED;
    }
#elif defined(NX_I2C_V1_F1_IRQ_READ)
    /* The short-read workaround ends in STOP. A ten-bit continuation is
     * limited to the read half of a write/read pair to the same endpoint. */
    if (endpoint->address_bits == 10U && request->count > 1U &&
        (request->count != 2U || !request->messages[1].read)) {
        return NX_ERROR_UNSUPPORTED;
    }
    for (size_t index = 0U; index + 1U < request->count; ++index) {
        if (request->messages[index].read) {
            return NX_ERROR_UNSUPPORTED;
        }
    }
#endif
    if (!state->initialized || state->stopping || state->faulted) {
        return NX_ERROR_STATE;
    }
    if (!storage_separate(endpoint, request, sizeof(*request)) ||
        !storage_separate(endpoint, request->messages,
                          request->count * sizeof(*request->messages)))
        return NX_ERROR_INVALID;
    for (size_t index = 0U; index < request->count; ++index) {
        const nx_i2c_message_t* message = &request->messages[index];
        if (!storage_separate(endpoint, nx_i2c_message_data(message),
                              message->length))
            return NX_ERROR_INVALID;
    }
    if ((endpoint->address_bits == 10U || request->count > 1U) &&
        !nx_i2c_v1_restart_timing((uint16_t)state->registers[CKCFG],
                                  state->peripheral_mhz)) {
        return NX_ERROR_UNSUPPORTED;
    }
    if (nx_request_state(&request->base) !=
        (admitted ? NX_REQUEST_QUEUED : NX_REQUEST_READY)) {
        return NX_ERROR_STATE;
    }
    if (request->base.deadline == NX_DEADLINE_NEVER) {
        return NX_ERROR_INVALID;
    }
    if (nx_deadline_expired(request->base.deadline, nx_time_now_us())) {
        return NX_ERROR_TIMEOUT;
    }
    if (state->dma != NULL) {
        for (size_t i = 0U; i < request->count; ++i) {
            const nx_i2c_message_t* message = &request->messages[i];
            result = nx_dma_buffer_validate(
                state->dma->regions, state->dma->region_count,
                nx_i2c_message_data(message), message->length, 1U,
                message->read ? NX_DMA_FROM_DEVICE : NX_DMA_TO_DEVICE);
            if (result != NX_SUCCESS) {
                return result;
            }
        }
    }
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (state->active != NULL || (state->registers[STAT1] & BUS_BUSY) != 0U ||
        !wire_idle(state) || !dma_idle(state->dma, DMA_ENABLE)) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_BUSY;
    }
    result = admitted ? nx_request_transition(&request->base, NX_REQUEST_ACTIVE)
                      : nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        state->active = request;
        state->address = endpoint->address;
        state->address_bits = endpoint->address_bits;
        state->message = 0U;
        state->transferred = 0U;
        state->terminal = NX_SUCCESS;
        state->registers[STAT0] &= ~(NACK | ARBITRATION | BUS_ERROR | OVERRUN);
        prepare_message(state);
        state->registers[CTL0] |= START;
    }
    nx_arch_irq_restore(mask);
    return result;
}

/** \brief Admission borrows caller storage without copying descriptors. */
static nx_result_t submit(void* context, nx_i2c_request_t* request) {
    return start(context, request, false);
}

/** \brief A queued adapter loan moves to ACTIVE without being readmitted. */
static nx_result_t start_admitted(void* context, nx_i2c_request_t* request) {
    return start(context, request, true);
}

/** \brief Controller identity is exact even for multiple addressed children. */
static bool on_port(const void* context, const nx_i2c_port_t* port) {
    const nx_i2c_v1_endpoint_t* endpoint = context;
    return endpoint != NULL && port != NULL &&
           port->ops == &nx_i2c_v1_async_ops &&
           port->context == endpoint->port &&
           nx_i2c_v1_address_valid(endpoint->address, endpoint->address_bits);
}

/** \brief Reuse owned timing across reset, with no hardware adoption. */
static bool clock_profile(const nx_i2c_v1_state_t* state, uint16_t* ccr,
                          uint8_t* rise) {
    if (state->timing_ccr == 0U) {
        return nx_i2c_v1_timing(state->peripheral_mhz, 100000U, ccr, rise);
    }
    uint16_t selected = state->timing_ccr;
    uint32_t count = selected & 0xFFFU;
    bool fast = (selected & 0x8000U) != 0U;
    uint32_t maximum = fast ? 400000U : 100000U;
    uint16_t fastest;
    if (!nx_i2c_v1_timing(state->peripheral_mhz, maximum, &fastest, rise) ||
        (selected & 0x7000U) != 0U || count < (fastest & 0xFFFU)) {
        return false;
    }
    *ccr = selected;
    return true;
}

/** \brief Program an admitted profile without changing publisher ownership. */
static void program_profile(nx_i2c_v1_state_t* state, uint16_t ccr,
                            uint8_t rise) {
    state->timing_ccr = ccr;
    state->registers[CTL0] = 0U;
    state->registers[CTL1] = state->peripheral_mhz;
    state->registers[CKCFG] = ccr;
    state->registers[RT] = rise;
    state->registers[ADDR0] = 1U << 14U;
    state->registers[CTL0] = ENABLE;
    state->phase = NX_I2C_V1_IDLE;
    state->stopping = false;
    state->faulted = false;
    state->initialized = true;
}

/** \brief Initialize a selected mode; polling storage is wholly independent. */
nx_result_t nx_i2c_v1_initialize(nx_i2c_v1_state_t* state) {
    if (state == NULL || state->registers == NULL ||
        !nx_i2c_v1_lines_valid(state->lines) || state->peripheral_mhz < 2U ||
        state->peripheral_mhz > 50U) {
        return NX_ERROR_INVALID;
    }
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        return NX_ERROR_CONTEXT;
    }
#if defined(NX_I2C_V1_FIXED_CHANNEL) && !defined(NX_STM32F1_I2C_DMA_WRITE) &&  \
    !defined(NX_STM32F1_I2C_DMA_READ)
    if (state->dma != NULL)
        return NX_ERROR_UNSUPPORTED;
#endif
    if (state->dma != NULL &&
#if defined(NX_I2C_V1_FIXED_CHANNEL)
        (!engine_valid(nx_i2c_v1_fixed_engine(state->dma)) ||
         (state->dma->tx.control != NULL && state->dma->rx.control != NULL) ||
#else
        (!engine_valid(&state->dma->tx) || !engine_valid(&state->dma->rx) ||
         state->dma->tx.control == state->dma->rx.control ||
#endif
         state->dma->regions == NULL || state->dma->region_count == 0U)) {
        return NX_ERROR_INVALID;
    }
    if (state->initialized || state->active != NULL || state->wake != NULL ||
        state->wake_publishers != 0U ||
        (state->registers[STAT1] & BUS_BUSY) != 0U || !wire_idle(state) ||
        !dma_idle(state->dma, DMA_ENABLE)) {
        return NX_ERROR_BUSY;
    }
    uint16_t ccr;
    uint8_t rise;
    if (!clock_profile(state, &ccr, &rise)) {
        return NX_ERROR_UNSUPPORTED;
    }
    program_profile(state, ccr, rise);
    return NX_SUCCESS;
}

/** \brief Detect error before consuming any data or advancing a prefix. */
static bool error(nx_i2c_v1_state_t* state, uint32_t flags) {
    nx_result_t result = (flags & ARBITRATION) != 0U ? NX_ERROR_ARBITRATION
                         : (flags & NACK) != 0U      ? NX_ERROR_NACK
                         : (flags & (BUS_ERROR | OVERRUN)) != 0U ? NX_ERROR_IO
                                                                 : NX_SUCCESS;
    if (result == NX_SUCCESS) {
        return false;
    }
    state->registers[STAT0] &= ~(NACK | ARBITRATION | BUS_ERROR | OVERRUN);
    begin_drain(state, result);
    return true;
}

/** \brief Consume at most two DATA bytes and never wait for a hardware flag. */
void nx_i2c_v1_irq(nx_i2c_v1_state_t* state) {
    if (state == NULL || !state->initialized) {
        return;
    }
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (!state->initialized || state->active == NULL ||
        state->phase == NX_I2C_V1_DRAIN) {
        nx_arch_irq_restore(mask);
        return;
    }
    /* Capture a publisher before restoring the incoming interrupt mask. */
    const nx_irq_wake_t* wake = state->wake;
    if (wake != NULL && state->wake_publishers != UINT16_MAX) {
        state->wake_publishers++;
    } else {
        wake = NULL;
    }
    uint32_t flags = state->registers[STAT0];
    if (!error(state, flags)) {
        if (nx_deadline_expired(state->active->base.deadline,
                                nx_time_now_us())) {
            begin_drain(state, NX_ERROR_TIMEOUT);
        } else {
            nx_i2c_message_t* message =
                &state->active->messages[state->message];
            size_t remaining = message->length - state->index;
            if ((state->phase == NX_I2C_V1_START ||
                 state->phase == NX_I2C_V1_TEN_READ_START) &&
                (flags & SB) != 0U) {
                bool ten_prefix = state->phase == NX_I2C_V1_START &&
                                  state->address_bits == 10U;
                state->registers[CTL0] &= ~(START | ACK | POS);
                if (!ten_prefix && message->read && message->length > 1U) {
                    state->registers[CTL0] |= ACK;
                }
                if (!ten_prefix && state->dma == NULL && message->read &&
                    message->length == 2U) {
#if defined(NX_I2C_V1_F1_IRQ_READ)
                    state->registers[CTL0] |= POS;
#else
                    state->registers[CTL0] =
                        (state->registers[CTL0] | POS) & ~ACK;
#endif
                }
                uint32_t address =
                    state->address_bits == 10U
                        ? 0xF0U | (((uint32_t)state->address >> 7U) & 6U)
                        : (uint32_t)state->address << 1U;
                NX_I2C_V1_WRITE_DATA(
                    state, address | (!ten_prefix && message->read ? 1U : 0U));
                state->phase =
                    ten_prefix ? NX_I2C_V1_TEN_LOW : NX_I2C_V1_ADDRESS;
            } else if (state->phase == NX_I2C_V1_TEN_LOW &&
                       (flags & ADD10) != 0U) {
                NX_I2C_V1_WRITE_DATA(state, state->address & 0xFFU);
                state->phase = NX_I2C_V1_TEN_ADDRESS;
            } else if (state->phase == NX_I2C_V1_TEN_ADDRESS && message->read &&
                       (flags & ADDRESS) != 0U) {
                /* No DMA request or message completion at the transmitter
                 * prefix. Reuse the already prepared stream after header-R. */
                clear_address(state);
                state->registers[CTL0] |= START;
                state->phase = NX_I2C_V1_TEN_READ_START;
#if defined(NX_I2C_V1_F1_IRQ_READ)
            } else if (state->phase == NX_I2C_V1_ADDRESS && message->read &&
                       state->dma == NULL && (flags & ADDRESS) != 0U) {
                f1_receive_address(state, message->length);
#endif
            } else if ((state->phase == NX_I2C_V1_ADDRESS ||
                        state->phase == NX_I2C_V1_TEN_ADDRESS) &&
                       (flags & ADDRESS) != 0U) {
#if defined(NX_I2C_V1_FIXED_CHANNEL)
                if (state->dma != NULL) {
                    /* RM0008 26.3.7: request DMA before opening ADDR stretch.
                     */
                    const uint32_t control = state->registers[CTL1] | DMA_ON;
                    state->registers[CTL1] =
                        message->read ? (control | DMA_LAST) & ~EVENT_IRQ
                                      : control;
                }
#else
                if (state->dma != NULL && message->read &&
                    message->length > 1U) {
                    state->registers[CTL1] |= DMA_LAST;
                }
#endif
                /* Commit ACK/POS and DMA LAST before releasing ADDR stretch. */
                clear_address(state);
                if (state->dma != NULL) {
                    state->phase = message->read ? NX_I2C_V1_DMA_READ
                                                 : NX_I2C_V1_DMA_WRITE;
#if !defined(NX_I2C_V1_FIXED_CHANNEL)
                    state->registers[CTL1] |= DMA_ON;
#endif
                } else if (!message->read) {
                    state->phase = NX_I2C_V1_WRITE;
                    state->registers[CTL1] |= BUFFER_IRQ;
                } else {
                    state->phase = message->length == 1U   ? NX_I2C_V1_READ_ONE
                                   : message->length == 2U ? NX_I2C_V1_READ_TWO
                                                           : NX_I2C_V1_READ;
                    if (message->length == 1U || message->length > 3U) {
                        state->registers[CTL1] |= BUFFER_IRQ;
                    }
                }
                if (message->read && message->length == 1U) {
                    end_message(state);
                }
            } else if (state->phase == NX_I2C_V1_WRITE && (flags & TXE) != 0U) {
                NX_I2C_V1_WRITE_DATA(state, message->buffer.tx[state->index]);
                state->registers[CTL1] &= ~BUFFER_IRQ;
                state->phase = NX_I2C_V1_WRITE_ACK;
            } else if (state->phase == NX_I2C_V1_WRITE_ACK &&
                       (flags & BTF) != 0U) {
                ++state->index;
                ++state->transferred;
                if (state->index == message->length) {
                    end_message(state);
                    next_message(state);
                } else {
                    NX_I2C_V1_WRITE_DATA(state,
                                         message->buffer.tx[state->index]);
                }
            } else if (state->phase == NX_I2C_V1_READ_ONE &&
                       (flags & RXNE) != 0U) {
                /* Short reads order STOP before the final DR access sequence.
                 */
                message->buffer.rx[state->index++] = NX_I2C_V1_READ_DATA(state);
                ++state->transferred;
                next_message(state);
#if defined(NX_I2C_V1_F1_IRQ_READ)
            } else if ((state->phase == NX_I2C_V1_READ_TWO ||
                        state->phase == NX_I2C_V1_READ) &&
                       (flags & BTF) != 0U) {
                f1_receive_btf(state, message->buffer.rx, remaining);
#else
            } else if ((state->phase == NX_I2C_V1_READ_TWO ||
                        (state->phase == NX_I2C_V1_READ && remaining == 2U)) &&
                       (flags & BTF) != 0U) {
                end_message(state);
                message->buffer.rx[state->index++] = NX_I2C_V1_READ_DATA(state);
                message->buffer.rx[state->index++] = NX_I2C_V1_READ_DATA(state);
                state->transferred += 2U;
                next_message(state);
            } else if (state->phase == NX_I2C_V1_READ && remaining == 3U &&
                       (flags & BTF) != 0U) {
                state->registers[CTL0] &= ~ACK;
                message->buffer.rx[state->index++] = NX_I2C_V1_READ_DATA(state);
                ++state->transferred;
                state->registers[CTL1] &= ~BUFFER_IRQ;
            } else if (state->phase == NX_I2C_V1_READ && remaining > 3U &&
                       (flags & RXNE) != 0U) {
                message->buffer.rx[state->index++] = NX_I2C_V1_READ_DATA(state);
                ++state->transferred;
                if (remaining == 4U) {
                    state->registers[CTL1] &= ~BUFFER_IRQ;
                }
#endif
            } else if (state->phase == NX_I2C_V1_DMA_WRITE_ACK &&
                       (flags & BTF) != 0U) {
                state->transferred =
                    (uint16_t)(state->transferred + message->length);
                end_message(state);
                next_message(state);
            }
        }
    }
    nx_arch_irq_restore(mask);
    /* Notification is a hint; join the publisher after signaling returns. */
    (void)nx_irq_wake_signal(wake);
    if (wake != NULL) {
        mask = nx_arch_irq_save();
        state->wake_publishers--;
        nx_arch_irq_restore(mask);
    }
}

#if defined(NX_STM32F1_I2C_DMA_READ)
/** \brief Preserve the final NACK and ask for STOP before detaching DMA. */
static void finish_fixed_receive(nx_i2c_v1_state_t* state,
                                 const nx_i2c_v1_dma_engine_t* engine) {
    if (*engine->count != 0U || (state->registers[STAT1] & MASTER) == 0U) {
        begin_drain(state, NX_ERROR_IO);
        return;
    }
    if (nx_deadline_expired(state->active->base.deadline, nx_time_now_us())) {
        begin_drain(state, NX_ERROR_TIMEOUT);
        return;
    }
    end_message(state);
    begin_drain(state, NX_SUCCESS);
    if ((*engine->control & DMA_ENABLE) != 0U)
        begin_drain(state, NX_ERROR_IO);
}
#endif

/** \brief TC acknowledges memory progress, then separately proves the wire. */
void nx_i2c_v1_dma_irq(nx_i2c_v1_state_t* state, bool receive) {
    if (state == NULL || !state->initialized || state->dma == NULL) {
        return;
    }
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    if (receive != (state->dma->rx.control != NULL))
        return;
#endif
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (!state->initialized) {
        nx_arch_irq_restore(mask);
        return;
    }
    const nx_i2c_v1_dma_engine_t* engine =
        receive ? &state->dma->rx : &state->dma->tx;
    uint32_t flags = (*engine->flags >> engine->flag_shift) & DMA_FLAGS;
    if (state->active == NULL || state->phase == NX_I2C_V1_DRAIN) {
        NX_I2C_V1_DMA_ACK(engine->clear, DMA_FLAGS << engine->flag_shift);
        nx_arch_irq_restore(mask);
        return;
    }
    const nx_irq_wake_t* wake = state->wake;
    if (wake != NULL && state->wake_publishers != UINT16_MAX) {
        state->wake_publishers++;
    } else {
        wake = NULL;
    }
    if (error(state, state->registers[STAT0])) {
        /* Peripheral terminal facts outrank an independent DMA TC. */
    } else if (state->phase !=
               (receive ? NX_I2C_V1_DMA_READ : NX_I2C_V1_DMA_WRITE)) {
        NX_I2C_V1_DMA_ACK(engine->clear, DMA_FLAGS << engine->flag_shift);
    } else if ((flags & DMA_ERRORS) != 0U) {
        begin_drain(state, NX_ERROR_IO);
#if defined(NX_STM32F1_I2C_DMA_READ)
    } else if (receive && (flags & DMA_COMPLETE) != 0U) {
        finish_fixed_receive(state, engine);
#endif
    } else if ((flags & DMA_COMPLETE) != 0U) {
#if !defined(NX_I2C_V1_FIXED_CHANNEL)
        detach_engine(engine);
#endif
        state->registers[CTL1] &= ~(DMA_ON | DMA_LAST);
#if defined(NX_I2C_V1_FIXED_CHANNEL)
        detach_engine(engine);
#endif
        if (*engine->count != 0U || (*engine->control & DMA_ENABLE) != 0U) {
            begin_drain(state, NX_ERROR_IO);
        } else if (nx_deadline_expired(state->active->base.deadline,
                                       nx_time_now_us())) {
            begin_drain(state, NX_ERROR_TIMEOUT);
        } else if (receive) {
            nx_i2c_message_t* message =
                &state->active->messages[state->message];
            state->transferred =
                (uint16_t)(state->transferred + message->length);
            if (message->length > 1U) {
                end_message(state);
            }
            next_message(state);
        } else {
            state->phase = NX_I2C_V1_DMA_WRITE_ACK;
        }
    }
    nx_arch_irq_restore(mask);
    (void)nx_irq_wake_signal(wake);
    if (wake != NULL) {
        mask = nx_arch_irq_save();
        state->wake_publishers--;
        nx_arch_irq_restore(mask);
    }
}

/** \brief Cancellation changes terminal intent, never invalidates memory. */
static nx_result_t cancel(void* context, nx_i2c_request_t* request) {
    nx_i2c_v1_state_t* state = context;
    if (state == NULL || request == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        return NX_ERROR_CONTEXT;
    }
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    nx_result_t result = state->active == request ? NX_SUCCESS : NX_ERROR_STATE;
    if (result == NX_SUCCESS) {
        begin_drain(state, NX_ERROR_CANCELLED);
    }
    nx_arch_irq_restore(mask);
    return result;
}

/** \brief Retain quarantine permanently until an explicit hardware proof. */
static void service(void* context) {
    nx_i2c_v1_state_t* state = context;
    if (state == NULL || !state->initialized || !nx_arch_is_privileged() ||
        nx_arch_in_isr() || nx_arch_irq_is_masked()) {
        return;
    }
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (state->active != NULL) {
        nx_time_us_t now = nx_time_now_us();
        if (state->phase != NX_I2C_V1_DRAIN &&
            nx_deadline_expired(state->active->base.deadline, now)) {
            begin_drain(state, NX_ERROR_TIMEOUT);
        }
        if (state->phase == NX_I2C_V1_DRAIN) {
            (void)error(state, state->registers[STAT0]);
            bool reset_due = false;
#if defined(NX_I2C_V1_FIXED_CHANNEL)
            reset_due = state->faulted && state->drain_deadline == 0U;
#endif
            /* A START pending at cancellation may acquire master after the
             * initial drain attempt. Observe that late ownership and request
             * its STOP instead of releasing or spinning inside the IRQ. */
            if (!reset_due && state->terminal != NX_ERROR_ARBITRATION &&
                (state->registers[STAT1] & MASTER) != 0U &&
                (state->registers[CTL0] & STOP) == 0U) {
                state->registers[CTL0] &= ~START;
                state->registers[CTL0] |= STOP;
            }
#if defined(NX_I2C_V1_FIXED_CHANNEL)
            detach_dma(state->dma);
            const bool dma_released =
                dma_idle(state->dma, DMA_ENABLE | DMA_IRQS);
            bool released = !reset_due && dma_released && wire_idle(state) &&
                            nx_i2c_v1_f1_drain_sources(state);
            if (reset_due || (!released && nx_deadline_expired(
                                               state->drain_deadline, now))) {
                if (state->terminal == NX_SUCCESS)
                    state->terminal = NX_ERROR_IO;
                state->faulted = true;
                state->drain_deadline = 0U;
                /* Local proof retires memory. Peer BUSY is checked on recover.
                 */
                released = dma_released && nx_i2c_v1_f1_retire_local(state);
            }
            if (released) {
#else
            if (dma_idle(state->dma, DMA_ENABLE | DMA_IRQS) &&
                wire_idle(state)) {
#endif
                nx_i2c_request_t* request = state->active;
                nx_result_t result = state->terminal;
                size_t transferred = state->transferred;
#if defined(NX_STM32F1_I2C_DMA_READ)
                if (result == NX_SUCCESS && state->dma != NULL &&
                    state->dma->rx.control != NULL)
                    transferred = request->messages[0].length;
#endif
                state->registers[CTL0] &= ~(ACK | POS);
#if !defined(NX_I2C_V1_FIXED_CHANNEL)
                if (state->ack_irqs != NULL) {
                    state->ack_irqs(state);
                }
#endif
                state->active = NULL;
                state->phase = NX_I2C_V1_IDLE;
                nx_request_settle(&request->base, result, transferred);
            } else if (nx_deadline_expired(state->drain_deadline, now)) {
                state->faulted = true;
                (void)nx_request_transition(&state->active->base,
                                            NX_REQUEST_QUARANTINED);
            }
        }
    }
    nx_arch_irq_restore(mask);
}

/** \brief Stop removes producers after the last borrowed object releases. */
static nx_result_t stop(void* context) {
    nx_i2c_v1_state_t* state = context;
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    /* A factory face exists before its cold controller is prepared. Once
     * registers are bound, even failed initialization keeps cleanup ownership.
     */
    if (state->registers == NULL) {
        return NX_ERROR_STATE;
    }
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        return NX_ERROR_CONTEXT;
    }
    state->stopping = true;
    if (state->active != NULL) {
        (void)cancel(state, state->active);
        service(state);
        if (state->active != NULL) {
            return NX_ERROR_BUSY;
        }
    }
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (state->wake_publishers != 0U) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_BUSY;
    }
    state->registers[CTL1] = state->peripheral_mhz;
    detach_dma(state->dma);
    if (!wire_idle(state) || !dma_idle(state->dma, DMA_ENABLE)) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_BUSY;
    }
    if (state->ack_irqs != NULL) {
        state->ack_irqs(state);
    }
    if (state->stop_irqs != NULL) {
        nx_result_t result = state->stop_irqs(state);
        if (result != NX_SUCCESS) {
            nx_arch_irq_restore(mask);
            return result;
        }
    }
#if defined(NX_I2C_V1_FIXED_CHANNEL)
    if (state->dma != NULL && !nx_i2c_v1_f1_drain_sources(state)) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_BUSY;
    }
#endif
    state->registers[CTL0] = 0U;
    state->wake = NULL;
    state->initialized = false;
    state->timing_ccr = 0U;
    nx_arch_irq_restore(mask);
    return NX_SUCCESS;
}

/** \brief Local reset only; pin authorization and nine clocks remain external.
 */
static nx_result_t recover(void* context) {
    nx_i2c_v1_state_t* state = context;
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        return NX_ERROR_CONTEXT;
    }
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (!state->initialized || state->stopping) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_STATE;
    }
    if (state->active != NULL || state->wake_publishers != 0U ||
        !dma_idle(state->dma, DMA_ENABLE)) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_BUSY;
    }
    if (!wire_idle(state) || (state->registers[STAT1] & BUS_BUSY) != 0U ||
        !NX_I2C_V1_LINES_HIGH(state)) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_IO;
    }
    uint16_t ccr;
    uint8_t rise;
    if (!clock_profile(state, &ccr, &rise)) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_UNSUPPORTED;
    }
    state->registers[CTL0] = 1U << 15U;
    nx_arch_dsb();
    program_profile(state, ccr, rise);
    nx_arch_irq_restore(mask);
    return NX_SUCCESS;
}

/** \brief Attach only while all publishers are unborrowed and policy checked.
 */
static nx_result_t attach_wake(void* context, const nx_irq_wake_t* wake,
                               uint8_t syscall_ceiling) {
    nx_i2c_v1_state_t* state = context;
    if (state == NULL || (wake != NULL && wake->notify == NULL)) {
        return NX_ERROR_INVALID;
    }
    if (!nx_arch_is_privileged() || nx_arch_in_isr() ||
        nx_arch_irq_is_masked()) {
        return NX_ERROR_CONTEXT;
    }
    if (!state->initialized || state->stopping || state->active != NULL) {
        return NX_ERROR_STATE;
    }
    if (state->validate_wake == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    nx_result_t result = state->validate_wake(state, wake, syscall_ceiling);
    if (result == NX_SUCCESS) {
        nx_arch_irq_state_t mask = nx_arch_irq_save();
        if (state->wake_publishers != 0U) {
            result = NX_ERROR_BUSY;
        } else {
            state->wake = wake;
        }
        nx_arch_irq_restore(mask);
    }
    return result;
}

/** \brief One shared table per selected bounded asynchronous controller mode.
 */
const nx_i2c_ops_t nx_i2c_v1_async_ops = {
    .recover = recover,
    .cancel = cancel,
    .service = service,
    .stop = stop,
    .attach_wake = attach_wake,
};

/** \brief No polling fallback is present in an IRQ/DMA addressed endpoint. */
const nx_i2c_endpoint_ops_t nx_i2c_v1_async_endpoint_ops = {
    .submit = submit,
    .start_admitted = start_admitted,
    .on_port = on_port,
};
