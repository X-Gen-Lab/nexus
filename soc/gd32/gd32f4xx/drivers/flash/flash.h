/**
 * \file            flash.h
 * \brief           Read-only main Flash controller and observed bank geometry
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_F4XX_FLASH_H
#define NX_GD_F4XX_FLASH_H
#include "nexus/io/flash_maintenance.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const nx_flash_geometry_t* geometry;
} nx_gd_fmc_read_t;

extern const nx_flash_ops_t nx_gd_fmc_read_ops;
extern const nx_flash_maintenance_ops_t nx_gd_fmc_inspect_ops;
nx_result_t nx_gd_fmc_read_prepare(nx_gd_fmc_read_t* state,
                                   const nx_flash_geometry_t* physical);
nx_result_t nx_gd_fmc_read_close(nx_gd_fmc_read_t* state);
#ifdef __cplusplus
}
#endif
#endif
