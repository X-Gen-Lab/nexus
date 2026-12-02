/**
 * \file            sdio.h
 * \brief           Private F470 finite card memory polling owner
 * \author          Nexus Team
 * \note            One serialized privileged task owns the selected socket.
 *                  Board owns stable power, pull-ups and debounced removal.
 *                  No card is probed by preparation or factory lookup.
 */
#ifndef NEXUS_GD32F470_SDIO_H
#define NEXUS_GD32F470_SDIO_H
#include "nexus/io/block.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Immutable limits, live through refused close and all retries. */
typedef struct {
    uint32_t poll_budget;
    uint32_t stop_timeout_us;
    uint16_t max_blocks;
    uint8_t bus_width;
    bool writable;
} nx_gd32_sdio_config_t;
/** \brief Static owner; first-use zero initialization is mandatory. */
typedef struct {
    const nx_gd32_sdio_config_t* config;
    nx_block_geometry_t geometry;
    uint32_t pin_fields[2][5];
    uint16_t rca;
    uint16_t effects;
    nx_block_state_t state;
    bool protocol_started;
    bool removed;
    bool transfer_pending;
    bool stop_pending;
    bool stop_at_end;
    bool history_lost;
    bool width_pending;
    uint8_t width;
} nx_gd32_sdio_t;
/** \brief Acquire infrastructure without commands; retain partial effects. */
nx_result_t nx_gd32_sdio_prepare(nx_gd32_sdio_t* state,
                                 const nx_gd32_sdio_config_t* config);
/** \brief Stop session, observe host idle, restore pads and owned clocks. */
nx_result_t nx_gd32_sdio_close(nx_gd32_sdio_t* state);
extern const nx_block_ops_t nx_gd32_sdio_ops;
extern const nx_block_ops_t nx_gd32_sdio_rw_ops;
extern const nx_block_ops_t nx_gd32_sdio_mmc_ops;
#ifdef __cplusplus
}
#endif
#endif
