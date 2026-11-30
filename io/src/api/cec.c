/**
 * \file            cec.c
 * \brief           Checked dispatch of raw HDMI-CEC frame operations.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/cec.h"
#include "dispatch_checks.h"

static bool valid_port(const nx_cec_port_t* port) {
    return nx_io_dispatch_span(port, sizeof(*port), _Alignof(nx_cec_port_t)) &&
           nx_io_dispatch_span(port->ops, sizeof(*port->ops),
                               _Alignof(nx_cec_ops_t)) &&
           port->context != NULL;
}

static bool output_overlap(const nx_cec_port_t* port, const void* output,
                           size_t bytes) {
    return nx_io_dispatch_overlap(output, bytes, port, sizeof(*port)) ||
           nx_io_dispatch_overlap(output, bytes, port->ops, sizeof(*port->ops));
}

nx_result_t nx_cec_port_send(const nx_cec_port_t* port, uint8_t destination,
                             const void* payload, size_t bytes) {
    if (!valid_port(port) || destination > NX_CEC_BROADCAST_ADDRESS ||
        bytes >= NX_CEC_FRAME_BYTES ||
        (bytes == 0U && destination == NX_CEC_BROADCAST_ADDRESS) ||
        (bytes != 0U && !nx_io_dispatch_span(payload, bytes, 1U)))
        return NX_ERROR_INVALID;
    return port->ops->send != NULL
               ? port->ops->send(port->context, destination, payload, bytes)
               : NX_ERROR_UNSUPPORTED;
}

nx_result_t nx_cec_port_transmit_status(const nx_cec_port_t* port) {
    if (!valid_port(port))
        return NX_ERROR_INVALID;
    return port->ops->transmit_status != NULL
               ? port->ops->transmit_status(port->context)
               : NX_ERROR_UNSUPPORTED;
}

nx_result_t nx_cec_port_receive(const nx_cec_port_t* port, void* frame,
                                size_t capacity, size_t* bytes) {
    if (!valid_port(port) || !nx_io_dispatch_span(frame, capacity, 1U) ||
        !nx_io_dispatch_span(bytes, sizeof(*bytes), _Alignof(size_t)) ||
        output_overlap(port, frame, capacity) ||
        output_overlap(port, bytes, sizeof(*bytes)) ||
        nx_io_dispatch_overlap(frame, capacity, bytes, sizeof(*bytes)))
        return NX_ERROR_INVALID;
    return port->ops->receive != NULL
               ? port->ops->receive(port->context, frame, capacity, bytes)
               : NX_ERROR_UNSUPPORTED;
}
