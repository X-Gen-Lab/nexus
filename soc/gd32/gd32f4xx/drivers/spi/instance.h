/**
 * \file            instance.h
 * \brief           GD32F470 SPI0 byte polling owner and static chip-select
 * binding \author          Nexus Team
 */
#ifndef NX_GD32_SPI_INSTANCE_H
#define NX_GD32_SPI_INSTANCE_H
#include "gd32f4xx_spi.h"
#if defined(NX_GD_SPI_WORD_OWNER)
#include "gd_spi.h"
#else
#include "nexus/io/spi.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t registers, gpio, clock_hz;
    unsigned sck, miso, mosi, cs;
} nx_gd32_spi_config_t;

typedef struct {
    const nx_gd32_spi_config_t* config;
    uint32_t mode, type, speed, pull, af, output;
    bool active, ready, pins_owned, fault;
} nx_gd32_spi_t;

typedef struct {
    nx_gd32_spi_t* port;
    uint32_t cs_gpio, max_hz;
    unsigned cs_pin, mode;
    bool lsb_first;
} nx_gd32_spi_endpoint_t;

extern const nx_spi_ops_t nx_gd32_spi_ops;
extern const nx_spi_endpoint_ops_t nx_gd32_spi_endpoint_ops;

/** \brief Check immutable route and cold peripheral ownership before effects.
 */
nx_result_t nx_gd32_spi_admit(nx_gd32_spi_t* port,
                              const nx_gd32_spi_config_t* config);
/** \brief Preload inactive GPIO CS, install AF5, and acquire the SPI0 gate. */
nx_result_t nx_gd32_spi_prepare(nx_gd32_spi_t* port,
                                const nx_gd32_spi_config_t* config);
/** \brief Withdraw an idle owner and restore only its selected GPIO fields. */
nx_result_t nx_gd32_spi_close(nx_gd32_spi_t* port);
#ifdef __cplusplus
}
#endif
#endif /* Selected word owner */
#endif
