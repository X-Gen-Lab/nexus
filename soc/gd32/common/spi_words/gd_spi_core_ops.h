/**
 * \file gd_spi_core_ops.h
 * \brief Concrete SPI byte and bus operations supplied by the selected owner.
 * \author Nexus Team
 */
#ifndef NX_GD_SPI_CORE_OPS_H
#define NX_GD_SPI_CORE_OPS_H
#include "nexus/io/spi.h"
nx_result_t nx_gd_spi_core_recover(void* context);
nx_result_t nx_gd_spi_core_bytes(void* context, const uint8_t* tx, uint8_t* rx,
                                 size_t length, nx_time_us_t deadline,
                                 size_t* transferred);
bool nx_gd_spi_core_on_port(const void* context, const nx_spi_port_t* bus);
extern const nx_spi_ops_t nx_gd32_spi_ops;
extern const nx_spi_endpoint_ops_t nx_gd32_spi_endpoint_ops;
#endif
