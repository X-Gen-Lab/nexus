/**
 * \file            flash.h
 * \brief           Independent F403 FMC owner and exact-density geometry
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_FLASH_H
#define NX_GD403_FLASH_H
#include "nexus/io/flash.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    GD403_FLASH_IDLE,
    GD403_FLASH_OWNED,
    GD403_FLASH_HARD_FAULT
} nx_gd403_flash_phase_t;
typedef struct {
    const nx_flash_geometry_t* geometry;
    volatile nx_gd403_flash_phase_t phase;
    bool writable;
    bool bank1;
    const uint8_t* protected_image;
} nx_gd403_flash_state_t;
extern const nx_flash_ops_t nx_gd403_flash_ops;
extern const nx_flash_ops_t nx_gd403_flash_read_only_ops;
nx_result_t nx_gd403_flash_prepare(nx_gd403_flash_state_t* owner,
                                   const nx_flash_geometry_t* geometry,
                                   uint32_t supply_mv);
nx_result_t
nx_gd403_flash_read_only_prepare(nx_gd403_flash_state_t* owner,
                                 const nx_flash_geometry_t* geometry);
nx_result_t nx_gd403_flash_close(nx_gd403_flash_state_t* owner);
nx_result_t nx_gd403_flash_read_only_close(nx_gd403_flash_state_t* owner);
#ifdef __cplusplus
}
#endif
#endif
