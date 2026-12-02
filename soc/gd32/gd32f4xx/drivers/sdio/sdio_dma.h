/**
 * \file            sdio_dma.h
 * \brief           Finite caller-borrowed F470 memory DMA on the same host
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_SDIO_DMA_H
#define NEXUS_GD32_SDIO_DMA_H
#include "nexus/io/block_async.h"
#include "nexus/io/dma.h"
#include "sdio.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Selected direction and DMA-visible RAM; storage stays immutable. */
typedef struct {
    nx_gd32_sdio_config_t host;
    nx_dma_memory_region_t primary_sram;
} nx_gd32_sdio_dma_config_t;
/** \brief Only an explicit DMA mode allocates this extension. */
typedef struct {
    nx_gd32_sdio_t host;
    const nx_gd32_sdio_dma_config_t* config;
    nx_block_request_t* active;
    nx_result_t terminal;
    uint16_t effects;
    bool started;
    bool history_lost;
    bool data_done;
    bool dma_done;
} nx_gd32_sdio_dma_t;
nx_result_t nx_gd32_sdio_dma_prepare(nx_gd32_sdio_dma_t* owner,
                                     const nx_gd32_sdio_dma_config_t* config);
nx_result_t nx_gd32_sdio_dma_close(nx_gd32_sdio_dma_t* owner);
extern const nx_block_ops_t nx_gd32_sdio_dma_block_ops;
extern const nx_block_async_ops_t nx_gd32_sdio_dma_ops;
#ifdef __cplusplus
}
#endif
#endif
