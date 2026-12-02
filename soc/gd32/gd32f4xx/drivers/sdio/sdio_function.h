/**
 * \file            sdio_function.h
 * \brief           Private explicit SDIO function control and finite PIO owner
 * \author          Nexus Team
 * \note            Config, optional payload state and zeroed owner outlive
 *                  refused close and every acquire-observed SETTLED borrow.
 */
#ifndef NEXUS_GD32_SDIO_FUNCTION_H
#define NEXUS_GD32_SDIO_FUNCTION_H
#include "nexus/io/sdio_io.h"
#include "sdio.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Allocated only by an explicitly selected CMD53 profile. */
typedef struct {
    nx_sdio_io_request_t* active;
    uint16_t block_bytes[7];
    uint32_t copied;
    uint32_t total;
    nx_result_t terminal;
    bool started;
    bool tx_queued;
    bool block_capable;
    bool abort_pending;
    bool history_lost;
} nx_gd32_sdio_payload_t;
/** \brief One immutable selected direction and bounded payload capability. */
typedef struct {
    nx_gd32_sdio_config_t host;
    nx_gd32_sdio_payload_t* payload;
    uint16_t max_blocks;
    uint16_t max_unit_bytes;
    bool write;
} nx_gd32_sdio_function_config_t;
/** \brief The typed function view and block lifecycle share this exact host. */
typedef struct {
    nx_gd32_sdio_t host;
    const nx_gd32_sdio_function_config_t* config;
    uint8_t functions;
    uint8_t enabled;
    bool selected;
    bool established;
} nx_gd32_sdio_function_t;
nx_result_t
nx_gd32_sdio_function_prepare(nx_gd32_sdio_function_t* owner,
                              const nx_gd32_sdio_function_config_t* config);
nx_result_t nx_gd32_sdio_function_close(nx_gd32_sdio_function_t* owner);
extern const nx_sdio_io_ops_t nx_gd32_sdio_function_ops;
extern const nx_sdio_io_ops_t nx_gd32_sdio_function_payload_ops;
extern const nx_block_ops_t nx_gd32_sdio_function_block_ops;
extern const nx_block_ops_t nx_gd32_sdio_function_payload_block_ops;
#ifdef __cplusplus
}
#endif
#endif
