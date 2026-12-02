/**
 * \file            data.h
 * \brief           GD32F470 data Flash controller state and lifecycle
 * \author          Nexus Team
 */
#ifndef NX_GD_F470_FLASH_DATA_H
#define NX_GD_F470_FLASH_DATA_H
#include "flash.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    nx_gd_fmc_read_t view;
    uint32_t data_from;
    bool owned;
} nx_gd_fmc_data_t;

extern const nx_flash_ops_t nx_gd_fmc_data_ops;
nx_result_t nx_gd_fmc_data_prepare(nx_gd_fmc_data_t* state,
                                   const nx_flash_geometry_t* physical,
                                   uint32_t code_bytes, uint32_t supply_mv);
nx_result_t nx_gd_fmc_data_close(nx_gd_fmc_data_t* state);

#ifdef __cplusplus
}
#endif
#endif
