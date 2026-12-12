/**
 * \file gd_quad_ops.c
 * \brief Concrete multiline port table with the linked GD32 owner.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd_quad.h"
const nx_spi_multiline_ops_t nx_gd_quad_ops = {.transfer = nx_gd_quad_transfer,
                                               .recover = nx_gd_quad_recover};
