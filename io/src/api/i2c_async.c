/**
 * \file            i2c_async.c
 * \brief           Checked finite I2C request dispatch
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "i2c_validation.h"
#include "nexus/io/i2c.h"

/** \brief Preparation cannot retain payload or change a hardware source. */
nx_result_t nx_i2c_request_prepare(nx_i2c_request_t* request,
                                   nx_i2c_message_t* messages, size_t count,
                                   nx_time_us_t deadline) {
    if (request == NULL ||
        (uintptr_t)request % _Alignof(nx_i2c_request_t) != 0U) {
        return NX_ERROR_INVALID;
    }
    nx_result_t result = nx_i2c_validate_fields(request, messages, count, NULL);
    if (result != NX_SUCCESS) {
        return result;
    }
    result = nx_request_prepare(&request->base, deadline);
    if (result == NX_SUCCESS) {
        request->messages = messages;
        request->count = count;
    }
    return result;
}

/** \brief Optional finite modes never silently execute a polling transaction.
 */
nx_result_t nx_i2c_endpoint_submit(const nx_i2c_endpoint_t* port,
                                   nx_i2c_request_t* request) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    return port->ops->submit != NULL ? port->ops->submit(port->context, request)
                                     : NX_ERROR_UNSUPPORTED;
}

/** \brief Transfer an existing adapter loan without duplicate admission. */
nx_result_t nx_i2c_endpoint_start_admitted(const nx_i2c_endpoint_t* port,
                                           nx_i2c_request_t* request) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    return port->ops->start_admitted != NULL
               ? port->ops->start_admitted(port->context, request)
               : NX_ERROR_UNSUPPORTED;
}

/** \brief Cancellation requests drain rather than revoking any loan. */
nx_result_t nx_i2c_port_cancel(const nx_i2c_port_t* port,
                               nx_i2c_request_t* request) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    return port->ops->cancel != NULL ? port->ops->cancel(port->context, request)
                                     : NX_ERROR_UNSUPPORTED;
}

/** \brief Bounded service retains the provider's authoritative request state.
 */
nx_result_t nx_i2c_port_service(const nx_i2c_port_t* port) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->service == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    port->ops->service(port->context);
    return NX_SUCCESS;
}

/** \brief Actual publisher policy is validated before retaining a wake sink. */
nx_result_t nx_i2c_port_attach_wake(const nx_i2c_port_t* port,
                                    const nx_irq_wake_t* wake,
                                    uint8_t syscall_ceiling) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    return port->ops->attach_wake != NULL
               ? port->ops->attach_wake(port->context, wake, syscall_ceiling)
               : NX_ERROR_UNSUPPORTED;
}
