/**
 * \file            cycle_probe_service.c
 * \brief           Optional raw cycle observations around typed I/O service.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "nexus/io/cycle_probe.h"

/** \brief Do not let optional collection overwrite a known immutable face. */
static bool usable_probe(const nx_io_cycle_probe_t* probe, const void* face,
                         size_t face_bytes, const void* methods,
                         size_t methods_bytes, const void* context) {
    return nx_io_dispatch_span(probe, sizeof(*probe),
                               _Alignof(nx_io_cycle_probe_t)) &&
           nx_io_dispatch_span(methods, methods_bytes, 1U) &&
           nx_io_dispatch_span(context, 1U, 1U) &&
           !nx_io_dispatch_overlap(probe, sizeof(*probe), face, face_bytes) &&
           !nx_io_dispatch_overlap(probe, sizeof(*probe), methods,
                                   methods_bytes) &&
           !nx_io_dispatch_overlap(probe, sizeof(*probe), context, 1U);
}

nx_result_t nx_uart_word_port_service_observed(const nx_uart_word_port_t* port,
                                               nx_io_cycle_probe_t* probe) {
    if (!nx_io_dispatch_span(port, sizeof(*port),
                             _Alignof(nx_uart_word_port_t)) ||
        port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->service == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    nx_io_cycle_token_t token = {NULL, 0U, false};
    if (usable_probe(probe, port, sizeof(*port), port->ops, sizeof(*port->ops),
                     port->context)) {
        (void)nx_io_cycle_probe_begin(probe, &token);
    }
    nx_uart_word_port_service(port);
    if (token.owner != NULL) {
        (void)nx_io_cycle_probe_end(probe, &token);
    }
    return NX_SUCCESS;
}

nx_result_t nx_spi_dma_transaction_service_observed(
    const nx_spi_dma_transaction_port_t* port, nx_io_cycle_probe_t* probe) {
    if (!nx_io_dispatch_span(port, sizeof(*port),
                             _Alignof(nx_spi_dma_transaction_port_t)) ||
        port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->service == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    nx_io_cycle_token_t token = {NULL, 0U, false};
    if (usable_probe(probe, port, sizeof(*port), port->ops, sizeof(*port->ops),
                     port->context)) {
        (void)nx_io_cycle_probe_begin(probe, &token);
    }
    nx_spi_dma_transaction_service(port);
    if (token.owner != NULL) {
        (void)nx_io_cycle_probe_end(probe, &token);
    }
    return NX_SUCCESS;
}
