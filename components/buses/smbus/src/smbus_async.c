/**
 * \file            smbus_async.c
 * \brief           SMBus packet owner retaining the I2C wire loan
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "smbus_internal.h"
#include <string.h>

/** \brief Enclose every external callback with the serialized reentry guard. */
static nx_result_t control(nx_smbus_t* owner) {
    if (!nx_smbus_span(owner, sizeof(*owner), _Alignof(nx_smbus_t)))
        return NX_ERROR_INVALID;
    if (nx_arch_in_isr() || nx_arch_irq_is_masked())
        return NX_ERROR_CONTEXT;
    if (owner->in_call)
        return NX_ERROR_BUSY;
    return owner->initialized ? NX_SUCCESS : NX_ERROR_STATE;
}
nx_result_t nx_smbus_initialize(nx_smbus_t* owner,
                                const nx_smbus_binding_t* binding) {
    if (!nx_smbus_span(owner, sizeof(*owner), _Alignof(nx_smbus_t)))
        return NX_ERROR_INVALID;
    if (nx_arch_in_isr() || nx_arch_irq_is_masked())
        return NX_ERROR_CONTEXT;
    if (owner->in_call || owner->initialized || owner->active != NULL)
        return NX_ERROR_BUSY;
    if (!nx_smbus_binding_valid(owner, sizeof(*owner), binding))
        return NX_ERROR_INVALID;
    if (binding->endpoint->ops->submit == NULL ||
        binding->controller->ops->cancel == NULL ||
        binding->controller->ops->service == NULL)
        return NX_ERROR_UNSUPPORTED;
    if (owner->generation == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    owner->in_call = true;
    bool matched =
        nx_i2c_endpoint_on_port(binding->endpoint, binding->controller);
    owner->in_call = false;
    if (!matched)
        return NX_ERROR_INVALID;
    owner->binding = binding;
    ++owner->generation;
    owner->initialized = true;
    owner->closing = false;
    nx_request_initialize(&owner->transfer.base);
    return NX_SUCCESS;
}

static bool outside_control(const nx_smbus_t* owner, const void* data,
                            size_t bytes) {
    return nx_smbus_outside_metadata(owner->binding, owner, sizeof(*owner),
                                     data, bytes);
}
nx_result_t nx_smbus_prepare(nx_smbus_t* owner, nx_smbus_request_t* request,
                             nx_smbus_tx_t tx, nx_smbus_rx_t rx,
                             nx_time_us_t deadline) {
    nx_result_t result = control(owner);
    if (result != NX_SUCCESS)
        return result;
    if (owner->closing)
        return NX_ERROR_STATE;
    if (owner->active == request)
        return NX_ERROR_BUSY;
    if (deadline == NX_DEADLINE_NEVER ||
        !nx_smbus_packet_valid(owner->binding, owner, sizeof(*owner), request,
                               sizeof(*request), _Alignof(nx_smbus_request_t),
                               tx, rx))
        return NX_ERROR_INVALID;
    result = nx_request_prepare(&request->base, deadline);
    if (result == NX_SUCCESS) {
        request->tx = tx;
        request->rx = rx;
        request->owner = owner;
        request->generation = owner->generation;
        request->pec = NX_SMBUS_PEC_NOT_CHECKED;
    }
    return result;
}

/** \brief Return only retired transport references, then final-publish outer.
 */
static nx_result_t finish(nx_smbus_t* owner, nx_result_t result) {
    nx_smbus_request_t* request = owner->active;
    result = nx_smbus_verify_packet(
        owner->binding->address, request->tx, request->rx,
        owner->transfer.base.transferred, result, &request->pec);
    size_t transferred = result == NX_SUCCESS ? request->tx.payload_bytes +
                                                    request->rx.payload_bytes
                                              : 0U;
    owner->active = NULL;
    owner->transfer.messages = NULL;
    owner->transfer.count = 0U;
    memset(owner->messages, 0, sizeof(owner->messages));
    nx_request_settle(&request->base, result, transferred);
    return result;
}
/** \brief Observe the inner acquire predicate; cancel never substitutes for it.
 */
static nx_result_t observe(nx_smbus_t* owner) {
    nx_request_state_t inner = nx_request_state(&owner->transfer.base);
    nx_request_state_t outer = nx_request_state(&owner->active->base);
    if (inner == NX_REQUEST_SETTLED)
        return finish(owner, owner->transfer.base.result);
    if (inner == NX_REQUEST_ACTIVE && outer == NX_REQUEST_QUEUED)
        (void)nx_request_transition(&owner->active->base, NX_REQUEST_ACTIVE);
    if (inner == NX_REQUEST_DRAINING || inner == NX_REQUEST_QUARANTINED ||
        inner == NX_REQUEST_READY) {
        if (outer == NX_REQUEST_QUEUED || outer == NX_REQUEST_ACTIVE)
            (void)nx_request_transition(&owner->active->base,
                                        NX_REQUEST_DRAINING);
        if (inner != NX_REQUEST_DRAINING && outer != NX_REQUEST_QUARANTINED)
            (void)nx_request_transition(&owner->active->base,
                                        NX_REQUEST_QUARANTINED);
    }
    return NX_ERROR_BUSY;
}
nx_result_t nx_smbus_submit(nx_smbus_t* owner, nx_smbus_request_t* request) {
    nx_result_t result = control(owner);
    if (result != NX_SUCCESS)
        return result;
    if (owner->closing)
        return NX_ERROR_STATE;
    if (owner->active != NULL)
        return NX_ERROR_BUSY;
    if (!nx_smbus_span(request, sizeof(*request),
                       _Alignof(nx_smbus_request_t)) ||
        !outside_control(owner, request, sizeof(*request)))
        return NX_ERROR_INVALID;
    if (request->owner != owner || request->generation != owner->generation ||
        nx_request_state(&request->base) != NX_REQUEST_READY)
        return NX_ERROR_STATE;
    if (!nx_smbus_packet_valid(owner->binding, owner, sizeof(*owner), request,
                               sizeof(*request), _Alignof(nx_smbus_request_t),
                               request->tx, request->rx) ||
        request->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    owner->in_call = true;
    if (nx_deadline_expired(request->base.deadline, nx_time_now_us())) {
        owner->in_call = false;
        return NX_ERROR_TIMEOUT;
    }
    result = nx_request_admit(&request->base, NX_REQUEST_QUEUED);
    if (result != NX_SUCCESS) {
        owner->in_call = false;
        return result;
    }
    owner->active = request;
    request->pec = NX_SMBUS_PEC_NOT_CHECKED;
    size_t count = nx_smbus_wire_messages(owner->binding->address, request->tx,
                                          request->rx, owner->messages);
    nx_request_initialize(&owner->transfer.base);
    result = nx_i2c_request_prepare(&owner->transfer, owner->messages, count,
                                    request->base.deadline);
    if (result == NX_SUCCESS)
        result =
            nx_i2c_endpoint_submit(owner->binding->endpoint, &owner->transfer);
    if (result != NX_SUCCESS)
        (void)finish(owner, result);
    else
        (void)observe(owner);
    owner->in_call = false;
    return NX_SUCCESS;
}
nx_result_t nx_smbus_service(nx_smbus_t* owner) {
    nx_result_t result = control(owner);
    if (result != NX_SUCCESS || owner->active == NULL)
        return result;
    owner->in_call = true;
    nx_i2c_port_service(owner->binding->controller);
    result = observe(owner);
    owner->in_call = false;
    return result;
}
/** \brief An already retired I2C packet wins a later cancellation request. */
static nx_result_t cancel_active(nx_smbus_t* owner) {
    if (nx_request_state(&owner->transfer.base) == NX_REQUEST_SETTLED) {
        (void)observe(owner);
        return NX_SUCCESS;
    }
    nx_result_t result =
        nx_i2c_port_cancel(owner->binding->controller, &owner->transfer);
    if (result == NX_SUCCESS && owner->active != NULL) {
        nx_request_state_t state = nx_request_state(&owner->active->base);
        if (state == NX_REQUEST_ACTIVE || state == NX_REQUEST_QUEUED)
            (void)nx_request_transition(&owner->active->base,
                                        NX_REQUEST_DRAINING);
        (void)observe(owner);
    }
    return result;
}
nx_result_t nx_smbus_cancel(nx_smbus_t* owner, nx_smbus_request_t* request) {
    nx_result_t result = control(owner);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_smbus_span(request, sizeof(*request),
                       _Alignof(nx_smbus_request_t)) ||
        !outside_control(owner, request, sizeof(*request)))
        return NX_ERROR_INVALID;
    if (request->owner != owner || request->generation != owner->generation)
        return NX_ERROR_STATE;
    if (nx_request_state(&request->base) == NX_REQUEST_SETTLED)
        return NX_SUCCESS;
    if (owner->active != request)
        return NX_ERROR_STATE;
    owner->in_call = true;
    result = cancel_active(owner);
    owner->in_call = false;
    return result;
}
nx_result_t nx_smbus_stop(nx_smbus_t* owner) {
    nx_result_t result = control(owner);
    if (result == NX_ERROR_STATE && owner->active == NULL &&
        owner->binding == NULL)
        return NX_SUCCESS;
    if (result != NX_SUCCESS)
        return result;
    owner->in_call = true;
    owner->closing = true;
    if (owner->active != NULL) {
        (void)cancel_active(owner);
        if (owner->active != NULL) {
            nx_i2c_port_service(owner->binding->controller);
            (void)observe(owner);
        }
    }
    result = owner->active != NULL ? NX_ERROR_BUSY : NX_SUCCESS;
    if (result == NX_SUCCESS) {
        owner->binding = NULL;
        owner->initialized = false;
    }
    owner->in_call = false;
    return result;
}
