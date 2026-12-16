/**
 * \file            smbus.c
 * \brief           Blocking SMBus transactions and shared packet PEC
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "smbus_internal.h"

/** \brief Check an entire object before dereferencing its typed fields. */
bool nx_smbus_span(const void* data, size_t bytes, size_t alignment) {
    return data != NULL && (uintptr_t)data % alignment == 0U &&
           bytes <= UINTPTR_MAX - (uintptr_t)data;
}
/** \brief Every compared extent has already passed nonwrapping admission. */
static bool overlap(const void* a, size_t an, const void* b, size_t bn) {
    return (uintptr_t)a < (uintptr_t)b + bn && (uintptr_t)b < (uintptr_t)a + an;
}
/** \brief Reject metadata aliases before retaining the immutable binding. */
bool nx_smbus_binding_valid(const void* owner, size_t owner_bytes,
                            const nx_smbus_binding_t* binding) {
    return nx_smbus_span(binding, sizeof(*binding),
                         _Alignof(nx_smbus_binding_t)) &&
           !overlap(owner, owner_bytes, binding, sizeof(*binding)) &&
           binding->address >= 8U && binding->address <= 119U &&
           nx_smbus_span(binding->endpoint, sizeof(*binding->endpoint),
                         _Alignof(nx_i2c_endpoint_t)) &&
           nx_smbus_span(binding->controller, sizeof(*binding->controller),
                         _Alignof(nx_i2c_port_t)) &&
           nx_smbus_span(binding->endpoint->ops,
                         sizeof(*binding->endpoint->ops),
                         _Alignof(nx_i2c_endpoint_ops_t)) &&
           nx_smbus_span(binding->controller->ops,
                         sizeof(*binding->controller->ops),
                         _Alignof(nx_i2c_ops_t)) &&
           binding->endpoint->context != NULL &&
           binding->controller->context != NULL &&
           !overlap(owner, owner_bytes, binding->endpoint,
                    sizeof(*binding->endpoint)) &&
           !overlap(owner, owner_bytes, binding->controller,
                    sizeof(*binding->controller)) &&
           !overlap(owner, owner_bytes, binding->endpoint->ops,
                    sizeof(*binding->endpoint->ops)) &&
           !overlap(owner, owner_bytes, binding->controller->ops,
                    sizeof(*binding->controller->ops)) &&
           !overlap(owner, owner_bytes, binding->endpoint->context, 1U) &&
           !overlap(owner, owner_bytes, binding->controller->context, 1U);
}

/** \brief Known public metadata is never writable or transmitted packet data.
 */
bool nx_smbus_outside_metadata(const nx_smbus_binding_t* binding,
                               const void* owner, size_t owner_bytes,
                               const void* data, size_t bytes) {
    return nx_smbus_span(data, bytes, 1U) &&
           !overlap(data, bytes, owner, owner_bytes) &&
           !overlap(data, bytes, binding, sizeof(*binding)) &&
           !overlap(data, bytes, binding->endpoint,
                    sizeof(*binding->endpoint)) &&
           !overlap(data, bytes, binding->controller,
                    sizeof(*binding->controller)) &&
           !overlap(data, bytes, binding->endpoint->ops,
                    sizeof(*binding->endpoint->ops)) &&
           !overlap(data, bytes, binding->controller->ops,
                    sizeof(*binding->controller->ops)) &&
           !overlap(data, bytes, binding->endpoint->context, 1U) &&
           !overlap(data, bytes, binding->controller->context, 1U);
}

/** \brief Validate packet grammar and every reserved byte before admission. */
bool nx_smbus_packet_valid(const nx_smbus_binding_t* binding, const void* owner,
                           size_t owner_bytes, const void* request,
                           size_t request_bytes, size_t align, nx_smbus_tx_t tx,
                           nx_smbus_rx_t rx) {
    if (!nx_smbus_span(request, request_bytes, align) ||
        !nx_smbus_outside_metadata(binding, owner, owner_bytes, request,
                                   request_bytes) ||
        (tx.payload_bytes == 0U && rx.payload_bytes == 0U) ||
        tx.payload_bytes > NX_SMBUS_MAX_PAYLOAD_BYTES ||
        rx.payload_bytes > NX_SMBUS_MAX_PAYLOAD_BYTES ||
        (tx.payload_bytes == 0U && (tx.data != NULL || tx.pec != NULL)) ||
        (rx.payload_bytes == 0U && (rx.data != NULL || rx.capacity != 0U)))
        return false;
    size_t tx_wire = tx.payload_bytes;
    if (tx.payload_bytes != 0U && rx.payload_bytes == 0U) {
        if (!nx_smbus_span(tx.data, tx.payload_bytes + 1U, 1U) ||
            (uintptr_t)tx.pec != (uintptr_t)tx.data + tx.payload_bytes)
            return false;
        ++tx_wire;
    } else if (tx.pec != NULL) {
        return false;
    }
    if (tx_wire != 0U && (!nx_smbus_outside_metadata(
                              binding, owner, owner_bytes, tx.data, tx_wire) ||
                          overlap(tx.data, tx_wire, request, request_bytes)))
        return false;
    if (rx.payload_bytes != 0U &&
        (rx.capacity < rx.payload_bytes + 1U ||
         !nx_smbus_outside_metadata(binding, owner, owner_bytes, rx.data,
                                    rx.capacity) ||
         overlap(rx.data, rx.capacity, request, request_bytes) ||
         (tx_wire != 0U && overlap(rx.data, rx.capacity, tx.data, tx_wire))))
        return false;
    return true;
}

/** \brief SMBus CRC8, polynomial07h, zero seed, no reflection or final XOR. */
static uint8_t byte_pec(uint8_t pec, uint8_t byte) {
    pec ^= byte;
    for (unsigned i = 0U; i < 8U; ++i)
        pec =
            (uint8_t)(((uint32_t)pec << 1U) ^ ((pec & 0x80U) != 0U ? 7U : 0U));
    return pec;
}
/** \brief A packet PEC includes both direction addresses and every payload. */
static uint8_t tx_pec(uint8_t address, nx_smbus_tx_t tx) {
    uint8_t pec = 0U;
    if (tx.payload_bytes != 0U) {
        pec = byte_pec(pec, (uint8_t)(address << 1U));
        for (size_t i = 0U; i < tx.payload_bytes; ++i)
            pec = byte_pec(pec, tx.data[i]);
    }
    return pec;
}
size_t nx_smbus_wire_messages(uint8_t address, nx_smbus_tx_t tx,
                              nx_smbus_rx_t rx, nx_i2c_message_t messages[2]) {
    size_t count = 0U;
    if (tx.payload_bytes != 0U) {
        size_t bytes = tx.payload_bytes;
        if (rx.payload_bytes == 0U) {
            *tx.pec = tx_pec(address, tx);
            ++bytes;
        }
        messages[count++] = nx_i2c_message_write(tx.data, bytes);
    }
    if (rx.payload_bytes != 0U)
        messages[count++] = nx_i2c_message_read(rx.data, rx.payload_bytes + 1U);
    return count;
}
nx_result_t nx_smbus_verify_packet(uint8_t address, nx_smbus_tx_t tx,
                                   nx_smbus_rx_t rx, size_t actual,
                                   nx_result_t result,
                                   nx_smbus_pec_state_t* integrity) {
    size_t wire_bytes = tx.payload_bytes + rx.payload_bytes + 1U;
    if (result == NX_SUCCESS && actual != wire_bytes)
        result = NX_ERROR_IO;
    if (result == NX_SUCCESS && rx.payload_bytes != 0U) {
        uint8_t pec = byte_pec(tx_pec(address, tx),
                               (uint8_t)(((unsigned)address << 1U) | 1U));
        for (size_t i = 0U; i < rx.payload_bytes; ++i)
            pec = byte_pec(pec, rx.data[i]);
        bool valid = pec == rx.data[rx.payload_bytes];
        *integrity = valid ? NX_SMBUS_PEC_VALID : NX_SMBUS_PEC_ERROR;
        if (!valid)
            result = NX_ERROR_IO;
    }
    return result;
}
nx_result_t nx_smbus_transaction(const nx_smbus_binding_t* binding,
                                 nx_smbus_tx_t tx, nx_smbus_rx_t rx,
                                 nx_time_us_t deadline,
                                 nx_smbus_pec_state_t* integrity) {
    nx_i2c_message_t messages[2];
    if (nx_arch_in_isr() || nx_arch_irq_is_masked())
        return NX_ERROR_CONTEXT;
    if (deadline == NX_DEADLINE_NEVER ||
        !nx_smbus_binding_valid(messages, sizeof(messages), binding) ||
        !nx_smbus_packet_valid(binding, messages, sizeof(messages), integrity,
                               sizeof(*integrity),
                               _Alignof(nx_smbus_pec_state_t), tx, rx))
        return NX_ERROR_INVALID;
    if (!binding->endpoint->ops->transaction)
        return NX_ERROR_UNSUPPORTED;
    if (!nx_i2c_endpoint_on_port(binding->endpoint, binding->controller))
        return NX_ERROR_INVALID;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    *integrity = NX_SMBUS_PEC_NOT_CHECKED;
    size_t actual = 0U;
    size_t count = nx_smbus_wire_messages(binding->address, tx, rx, messages);
    nx_result_t rc = nx_i2c_endpoint_transaction(binding->endpoint, messages,
                                                 count, deadline, &actual);
    return nx_smbus_verify_packet(binding->address, tx, rx, actual, rc,
                                  integrity);
}
