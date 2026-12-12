/**
 * \file            current_ref.c
 * \brief           Checked dispatch for a nominal current-reference setting
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/current_ref.h"
#include "dispatch_checks.h"

static bool valid(const nx_current_ref_port_t* port) {
    return nx_io_dispatch_span(port, sizeof(*port),
                               _Alignof(nx_current_ref_port_t)) &&
           port->context &&
           nx_io_dispatch_span(port->ops, sizeof(*port->ops),
                               _Alignof(nx_current_ref_ops_t));
}
nx_result_t nx_current_ref_port_set(const nx_current_ref_port_t* port,
                                    int32_t microamps) {
    if (!valid(port))
        return NX_ERROR_INVALID;
    return port->ops->set ? port->ops->set(port->context, microamps)
                          : NX_ERROR_UNSUPPORTED;
}
nx_result_t nx_current_ref_port_setting(const nx_current_ref_port_t* port,
                                        nx_current_ref_setting_t* out) {
    if (!valid(port) ||
        !nx_io_dispatch_span(out, sizeof(*out),
                             _Alignof(nx_current_ref_setting_t)) ||
        nx_io_dispatch_overlap(port, sizeof(*port), out, sizeof(*out)) ||
        nx_io_dispatch_overlap(port->ops, sizeof(*port->ops), out,
                               sizeof(*out)) ||
        (const void*)out == port->context)
        return NX_ERROR_INVALID;
    return port->ops->setting ? port->ops->setting(port->context, out)
                              : NX_ERROR_UNSUPPORTED;
}
