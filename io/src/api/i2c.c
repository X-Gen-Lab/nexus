/**
 * \file            i2c.c
 * \brief           Checked typed dispatch and finite message admission bounds
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/i2c.h"
#include "i2c_validation.h"

const nx_i2c_limits_t nx_i2c_bounded_limits = {
    NX_I2C_BOUNDED_MAX_MESSAGES, NX_I2C_BOUNDED_MAX_MESSAGE_BYTES,
    (size_t)NX_I2C_BOUNDED_MAX_MESSAGES* NX_I2C_BOUNDED_MAX_MESSAGE_BYTES};

/** \brief Dispatch using this face's exact instance state. */
nx_result_t nx_i2c_port_recover(const nx_i2c_port_t* port) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->recover == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    return port->ops->recover(port->context);
}

/** \brief Dispatch using this face's exact instance state. */
nx_result_t nx_i2c_endpoint_transaction(const nx_i2c_endpoint_t* port,
                                        nx_i2c_message_t* messages,
                                        size_t count, nx_time_us_t deadline,
                                        size_t* transferred) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->transaction == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    return port->ops->transaction(port->context, messages, count, deadline,
                                  transferred);
}

/** \brief Address intervals are checked before any overflow-prone addition. */
static bool overlap(uintptr_t first, size_t first_size, uintptr_t second,
                    size_t second_size) {
    return first < second + second_size && second < first + first_size;
}

/** \brief Reject mutable/control aliasing before acquiring hardware or storage.
 */
nx_result_t nx_i2c_validate_fields(const nx_i2c_request_t* request,
                                   const nx_i2c_message_t* messages,
                                   size_t count,
                                   const nx_i2c_limits_t* limits) {
    if (request == NULL ||
        (uintptr_t)request % _Alignof(nx_i2c_request_t) != 0U ||
        messages == NULL || count == 0U ||
        count > SIZE_MAX / sizeof(*messages) ||
        (uintptr_t)messages % _Alignof(nx_i2c_message_t) != 0U) {
        return NX_ERROR_INVALID;
    }
    if (limits != NULL && count > limits->max_messages) {
        return NX_ERROR_UNSUPPORTED;
    }
    uintptr_t control = (uintptr_t)request;
    uintptr_t descriptors = (uintptr_t)messages;
    size_t descriptor_size = count * sizeof(*messages);
    if (sizeof(*request) > UINTPTR_MAX - control ||
        descriptor_size > UINTPTR_MAX - descriptors ||
        overlap(control, sizeof(*request), descriptors, descriptor_size)) {
        return NX_ERROR_INVALID;
    }
    size_t total = 0U;
    for (size_t i = 0U; i < count; ++i) {
        const nx_i2c_message_t* item = &messages[i];
        uintptr_t data = (uintptr_t)nx_i2c_message_data(item);
        if (nx_i2c_message_data(item) == NULL || item->length == 0U ||
            item->length > UINTPTR_MAX - data ||
            item->length > SIZE_MAX - total) {
            return NX_ERROR_INVALID;
        }
        if (limits != NULL) {
            if (item->length > limits->max_message_bytes ||
                item->length > limits->max_total_bytes - total) {
                return NX_ERROR_UNSUPPORTED;
            }
        }
        total += item->length;
        if (overlap(data, item->length, control, sizeof(*request)) ||
            overlap(data, item->length, descriptors, descriptor_size)) {
            return NX_ERROR_INVALID;
        }
        for (size_t j = 0U; j < i; ++j) {
            const nx_i2c_message_t* prior = &messages[j];
            if (item->read != prior->read &&
                overlap(data, item->length,
                        (uintptr_t)nx_i2c_message_data(prior), prior->length)) {
                return NX_ERROR_INVALID;
            }
        }
    }
    return NX_SUCCESS;
}

/** \brief Validate the eventual control address without a temporary request. */
nx_result_t nx_i2c_request_validate(const nx_i2c_request_t* request) {
    if (request == NULL ||
        (uintptr_t)request % _Alignof(nx_i2c_request_t) != 0U) {
        return NX_ERROR_INVALID;
    }
    return nx_i2c_validate_fields(request, request->messages, request->count,
                                  NULL);
}

/** \brief The selected counter budget is checked before any hardware effect.
 */
nx_result_t nx_i2c_request_validate_limits(const nx_i2c_request_t* request,
                                           const nx_i2c_limits_t* limits) {
    if (request == NULL ||
        (uintptr_t)request % _Alignof(nx_i2c_request_t) != 0U ||
        limits == NULL || limits->max_messages == 0U ||
        limits->max_message_bytes == 0U || limits->max_total_bytes == 0U) {
        return NX_ERROR_INVALID;
    }
    return nx_i2c_validate_fields(request, request->messages, request->count,
                                  limits);
}

/** \brief Exact controller identity precedes adapter admission. */
bool nx_i2c_endpoint_on_port(const nx_i2c_endpoint_t* endpoint,
                             const nx_i2c_port_t* port) {
    return endpoint != NULL && endpoint->ops != NULL &&
           endpoint->context != NULL && port != NULL && port->ops != NULL &&
           port->context != NULL && endpoint->ops->on_port != NULL &&
           endpoint->ops->on_port(endpoint->context, port);
}

/** \brief Successful stop proves complete source release. */
nx_result_t nx_i2c_port_stop(const nx_i2c_port_t* port) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    return port->ops->stop != NULL ? port->ops->stop(port->context)
                                   : NX_ERROR_UNSUPPORTED;
}
