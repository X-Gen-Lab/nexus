/**
 * \file            cec.h
 * \brief           Raw HDMI-CEC frames through a statically selected port.
 * \author          Nexus Team
 */
#ifndef NEXUS_IO_CEC_H
#define NEXUS_IO_CEC_H

#include "nexus/core/status.h"
#include "nexus/io/fwd.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Maximum frame length including the one-byte CEC header. */
#define NX_CEC_FRAME_BYTES 16U
/** \brief Destination address for a broadcast data frame. */
#define NX_CEC_BROADCAST_ADDRESS 15U

/** \brief Immutable operations for a selected controller instance. */
typedef struct {
    nx_result_t (*send)(void* context, uint8_t destination, const void* payload,
                        size_t bytes);
    nx_result_t (*transmit_status)(void* context);
    nx_result_t (*receive)(void* context, void* frame, size_t capacity,
                           size_t* bytes);
} nx_cec_ops_t;

/** \brief Stable identity whose lifecycle is owned by the platform. */
struct nx_cec_port {
    const nx_cec_ops_t* ops;
    void* context;
};

/**
 * \brief Start one raw frame from the configured source address.
 * \note One serialized privileged thread calls the port operations. The
 *       provider copies at most fifteen payload bytes before returning.
 *       A zero-length payload sends a directed header-only poll. Each
 *       accepted call submits one frame attempt. Arbitration can delay it.
 */
nx_result_t nx_cec_port_send(const nx_cec_port_t* port, uint8_t destination,
                             const void* payload, size_t bytes);

/**
 * \brief Observe the most recently accepted transmission.
 * \return EMPTY before a submission, BUSY while pending, SUCCESS after wire
 *         completion, NACK on missing acknowledgement, IO on a line error,
 *         or CANCELLED if stopping withdrew the transmission.
 */
nx_result_t nx_cec_port_transmit_status(const nx_cec_port_t* port);

/**
 * \brief Copy one raw received frame, including its CEC header.
 * \note The provider retains one complete frame until read with sufficient
 *       capacity. EMPTY indicates that no reception is pending. OVERFLOW
 *       indicates insufficient capacity or an oversized incoming frame.
 *       The frame and byte-count outputs must be separate caller storage.
 */
nx_result_t nx_cec_port_receive(const nx_cec_port_t* port, void* frame,
                                size_t capacity, size_t* bytes);

#ifdef __cplusplus
}
#endif
#endif
