/**
 * \file gd_spi_core_ops.c
 * \brief Shared legacy byte and controller faces for the compiled SPI owner.
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd_spi_core_ops.h"
const nx_spi_ops_t nx_gd32_spi_ops = {.recover = nx_gd_spi_core_recover};
const nx_spi_endpoint_ops_t nx_gd32_spi_endpoint_ops = {
    .transfer = nx_gd_spi_core_bytes, .on_port = nx_gd_spi_core_on_port};
