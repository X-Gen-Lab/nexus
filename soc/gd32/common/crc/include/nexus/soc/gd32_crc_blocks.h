/**
 * \file            gd32_crc_blocks.h
 * \brief           GD32 fixed-polynomial CRC over discontiguous whole words
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_CRC_BLOCKS_H
#define NEXUS_GD32_CRC_BLOCKS_H
#include "nexus/io/crc.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief An immutable aligned word array with an exact byte length. */
typedef struct {
    const uint32_t* words;
    size_t bytes;
} nx_gd_crc_block_t;
/**
 * \brief Compute one CRC across all blocks under one absolute deadline.
 * \param[in] port Prepared GD32 CRC face owned by the serialized privileged
 * task. \param[in] blocks Ranges in stream order; empty ranges need no storage.
 * \param[in] count Number of ranges. Zero ranges produce the initial
 * 0xffffffff. \param[in] deadline Absolute live core deadline through final
 * readback. \param[out] result Independent aligned output published only on
 * success. \note Uses the word order, polynomial and initial value of
 * nx_crc_port_compute. Each nonempty block must contain whole aligned 32-bit
 * words. A one-, two- or three-byte tail rejects the request before reset. The
 * next call starts fresh.
 */
nx_result_t nx_gd_crc_compute_blocks(const nx_crc_port_t* port,
                                     const nx_gd_crc_block_t* blocks,
                                     size_t count, nx_time_us_t deadline,
                                     uint32_t* result);
#ifdef __cplusplus
}
#endif
#endif
