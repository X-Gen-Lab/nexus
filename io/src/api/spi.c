/**
 * \file            spi.c
 *
 * \brief           Checked typed SPI polling and controller dispatch
 *
 * \author          Nexus Team
 *
 * \version         1.0.0
 *
 * \date            2026-10-10
 *
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/spi.h"

/** \brief An adapter must never borrow work for a different execution bus. */
bool nx_spi_endpoint_on_port(const nx_spi_endpoint_t* endpoint,
                             const nx_spi_port_t* port) {
    return endpoint != NULL && endpoint->ops != NULL &&
           endpoint->context != NULL && endpoint->ops->on_port != NULL &&
           port != NULL && port->ops != NULL && port->context != NULL &&
           endpoint->ops->on_port(endpoint->context, port);
}

/** \brief Dispatch using this face's exact instance state. */
nx_result_t nx_spi_port_recover(const nx_spi_port_t* port) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->recover == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    return port->ops->recover(port->context);
}

/** \brief Dispatch using this face's exact instance state. */
nx_result_t nx_spi_endpoint_transfer(const nx_spi_endpoint_t* port,
                                     const uint8_t* tx, uint8_t* rx,
                                     size_t length, nx_time_us_t deadline,
                                     size_t* transferred) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->transfer == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    return port->ops->transfer(port->context, tx, rx, length, deadline,
                               transferred);
}

/** \brief Optional finite-mode method dispatch preserves the exact bus context.
 */
nx_result_t nx_spi_port_stop(const nx_spi_port_t* port) {
    if (port == NULL || port->ops == NULL || port->context == NULL) {
        return NX_ERROR_INVALID;
    }
    if (port->ops->stop == NULL) {
        return NX_ERROR_UNSUPPORTED;
    }
    return port->ops->stop(port->context);
}
