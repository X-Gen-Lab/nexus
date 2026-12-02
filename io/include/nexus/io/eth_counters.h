/**
 * \file            eth_counters.h
 * \brief           Optional hardware frame counters on a selected Ethernet MAC
 * \author          Nexus Team
 */
#ifndef NX_IO_ETH_COUNTERS_H
#define NX_IO_ETH_COUNTERS_H
#include "nexus/core/status.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/** \brief Six independently sampled, saturating 32-bit hardware counts since
 *         the selected MAC session began. UINT32_MAX is a lower bound.
 * \note Reading preserves counts and acknowledges their threshold indications.
 *       Frames may arrive between individual register reads.
 */
typedef struct {
    uint32_t tx_single_collision_good;
    uint32_t tx_multiple_collision_good;
    uint32_t tx_good;
    uint32_t rx_crc_error;
    uint32_t rx_alignment_error;
    uint32_t rx_unicast_good;
} nx_eth_counters_t;

/** \brief Immutable optional view of the same physical MAC and session. */
typedef struct {
    nx_result_t (*read)(void* context, nx_eth_counters_t* counters);
    void* context;
} nx_eth_counters_port_t;

/** \brief Read six hardware counters during a live MAC session.
 * \param[in] port Selected immutable counter view.
 * \param[out] counters Disjoint caller storage, updated together on success.
 * \return SUCCESS after all six reads, or a context, state or argument error.
 * \note The caller serializes this operation with Ethernet start and stop.
 */
static inline nx_result_t
nx_eth_counters_read(const nx_eth_counters_port_t* port,
                     nx_eth_counters_t* counters) {
    if (!port || !counters || !port->context || !port->read)
        return NX_ERROR_INVALID;
    const uintptr_t output = (uintptr_t)counters, face = (uintptr_t)port;
    if (output > UINTPTR_MAX - sizeof(*counters) ||
        face > UINTPTR_MAX - sizeof(*port) ||
        (output < face + sizeof(*port) && face < output + sizeof(*counters)))
        return NX_ERROR_INVALID;
    return port->read(port->context, counters);
}
#ifdef __cplusplus
}
#endif
#endif
