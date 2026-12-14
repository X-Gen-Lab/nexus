/**
 * \file            spi_transaction.c
 * \brief           Checked optional segmented SPI dispatch and span contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-17
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/spi_transaction.h"
#include "dispatch_checks.h"
#include "nexus/io/spi_multiline.h"

/** \brief A missing TX or RX span requests dummy clocks or discard. */
static bool overlap(const void* a, size_t an, const void* b, size_t bn) {
    return a != NULL && b != NULL && nx_io_dispatch_overlap(a, an, b, bn);
}

/** \brief Validate each span once, then compare writes against all TX and
 *         earlier RX. DMA has different fixed-cell and lifetime rules.
 */
static bool valid_transfer(const nx_spi_segment_t* segments, size_t count,
                           uint8_t bits, const size_t* output) {
    if (count == 0U || count > NX_SPI_MAX_SEGMENTS ||
        (bits != 8U && bits != 16U) ||
        !nx_io_dispatch_span(output, sizeof(*output), _Alignof(size_t))) {
        return false;
    }
    const size_t descriptors = count * sizeof(*segments);
    if (!nx_io_dispatch_span(segments, descriptors,
                             _Alignof(nx_spi_segment_t)) ||
        overlap(output, sizeof(*output), segments, descriptors)) {
        return false;
    }
    const size_t width = bits / 8U;
    size_t total = 0U;
    for (size_t i = 0U; i < count; ++i) {
        const nx_spi_segment_t* item = &segments[i];
        if (item->words == 0U || item->words > SIZE_MAX / width ||
            item->words > SIZE_MAX - total ||
            (bits == 8U && item->dummy > UINT8_MAX)) {
            return false;
        }
        total += item->words;
        const size_t bytes = item->words * width;
        if ((item->tx && !nx_io_dispatch_span(item->tx, bytes, width)) ||
            (item->rx && !nx_io_dispatch_span(item->rx, bytes, width)) ||
            overlap(output, sizeof(*output), item->tx, bytes) ||
            overlap(output, sizeof(*output), item->rx, bytes) ||
            overlap(item->rx, bytes, segments, descriptors)) {
            return false;
        }
    }
    for (size_t i = 0U; i < count; ++i) {
        const nx_spi_segment_t* item = &segments[i];
        if (item->rx == NULL) {
            continue;
        }
        const size_t bytes = item->words * width;
        for (size_t j = 0U; j < count; ++j) {
            const nx_spi_segment_t* other = &segments[j];
            const size_t other_bytes = other->words * width;
            if (overlap(item->rx, bytes, other->tx, other_bytes) ||
                (j < i && overlap(item->rx, bytes, other->rx, other_bytes))) {
                return false;
            }
        }
    }
    return true;
}

/** \brief Reject writes into the immutable binding before dispatch. */
nx_result_t
nx_spi_transaction_transfer(const nx_spi_transaction_endpoint_t* endpoint,
                            const nx_spi_segment_t* segments, size_t count,
                            uint8_t word_bits, nx_time_us_t deadline,
                            size_t* transferred) {
    if (endpoint == NULL || endpoint->ops == NULL ||
        endpoint->context == NULL ||
        !valid_transfer(segments, count, word_bits, transferred) ||
        overlap(transferred, sizeof(*transferred), endpoint,
                sizeof(*endpoint)) ||
        overlap(transferred, sizeof(*transferred), endpoint->ops,
                sizeof(*endpoint->ops))) {
        return NX_ERROR_INVALID;
    }
    for (size_t i = 0U; i < count; ++i) {
        size_t bytes = segments[i].words * (word_bits / 8U);
        if (overlap(segments[i].rx, bytes, endpoint, sizeof(*endpoint)) ||
            overlap(segments[i].rx, bytes, endpoint->ops,
                    sizeof(*endpoint->ops))) {
            return NX_ERROR_INVALID;
        }
    }
    return endpoint->ops->transfer == NULL
               ? NX_ERROR_UNSUPPORTED
               : endpoint->ops->transfer(endpoint->context, segments, count,
                                         word_bits, deadline, transferred);
}

nx_result_t nx_spi_multiline_transfer(const nx_spi_multiline_port_t* port,
                                      const nx_spi_segment_t* phases,
                                      const uint8_t* lanes, size_t count,
                                      nx_time_us_t deadline, size_t* complete) {
    if (!port || !port->ops || !port->context ||
        deadline == NX_DEADLINE_NEVER ||
        !nx_io_dispatch_span(lanes, count, 1U) ||
        !valid_transfer(phases, count, 8U, complete) ||
        overlap(complete, sizeof(*complete), lanes, count) ||
        overlap(complete, sizeof(*complete), port, sizeof(*port)) ||
        overlap(complete, sizeof(*complete), port->ops, sizeof(*port->ops)))
        return NX_ERROR_INVALID;
    for (size_t i = 0U; i < count; ++i) {
        const nx_spi_segment_t* phase = &phases[i];
        if ((lanes[i] != 1U && lanes[i] != 2U && lanes[i] != 4U) ||
            (lanes[i] != 1U && phase->rx && phase->tx) ||
            overlap(phase->rx, phase->words, lanes, count) ||
            overlap(phase->rx, phase->words, port, sizeof(*port)) ||
            overlap(phase->rx, phase->words, port->ops, sizeof(*port->ops)))
            return NX_ERROR_INVALID;
    }
    return port->ops->transfer
               ? port->ops->transfer(port->context, phases, lanes, count,
                                     deadline, complete)
               : NX_ERROR_UNSUPPORTED;
}
nx_result_t nx_spi_multiline_recover(const nx_spi_multiline_port_t* port) {
    if (!port || !port->ops || !port->context)
        return NX_ERROR_INVALID;
    return port->ops->recover ? port->ops->recover(port->context)
                              : NX_ERROR_UNSUPPORTED;
}
