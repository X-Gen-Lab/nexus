/**
 * \file            dma.h
 * \brief           Static SPI0 finite full-duplex DMA owner
 * \author          Nexus Team
 */
#ifndef NX_GD32F470_SPI_DMA_H
#define NX_GD32F470_SPI_DMA_H
#include "gd32f4xx_spi.h"
#include "gd_spi.h"
#include "nexus/io/dma.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_gd32_spi_config_t spi;
    nx_dma_memory_region_t primary;
    uint32_t endpoint_hz;
    unsigned endpoint_mode;
    bool lsb_first;
    uint8_t priority;
} nx_gd32_spi_dma_config_t;

typedef struct {
    nx_gd32_spi_t spi;
    const nx_gd32_spi_dma_config_t* config;
    nx_spi_request_t* request;
    nx_time_us_t drain_deadline;
    nx_result_t result;
    uint8_t observed[2], saved_priority[2];
    uint8_t vector_count;
    bool closing, started, draining, detached, cleaning, ownership_lost;
} nx_gd32_spi_dma_t;

nx_result_t nx_gd32_spi_dma_admit(nx_gd32_spi_dma_t* owner,
                                  const nx_gd32_spi_dma_config_t* config);
nx_result_t nx_gd32_spi_dma_prepare(nx_gd32_spi_dma_t* owner,
                                    const nx_gd32_spi_dma_config_t* config);
nx_result_t nx_gd32_spi_dma_close(nx_gd32_spi_dma_t* owner);
void nx_gd32_spi_dma_irq(nx_gd32_spi_dma_t* owner, unsigned index);
extern const nx_spi_ops_t nx_gd32_spi_dma_ops;
extern const nx_spi_endpoint_ops_t nx_gd32_spi_dma_endpoint_ops;
#ifdef __cplusplus
}
#endif
#endif
