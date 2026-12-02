/**
 * \file sqpi.h
 * \brief Exclusive GD32F470 EXMC serial PSRAM window
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_EXMC_SQPI_H
#define NX_GD_EXMC_SQPI_H
#include "exmc.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const nx_gd_exmc_pin_t* pins;
    size_t pin_count;
    uintptr_t address;
    size_t bytes;
    uint8_t clock_divisor;
} nx_gd_sqpi_config_t;
typedef struct {
    const nx_gd_sqpi_config_t* config;
    nx_memory_window_lease_t* loan;
    uint64_t epoch;
    uint32_t init_plan, read_plan, write_plan;
    nx_gd_exmc_pad_snapshot_t saved;
    bool syscfg, exmc, pads, programming, retiring, live;
} nx_gd_sqpi_t;
nx_result_t nx_gd_sqpi_prepare(nx_gd_sqpi_t*, const nx_gd_sqpi_config_t*);
nx_result_t nx_gd_sqpi_stop(nx_gd_sqpi_t*);
extern const nx_external_bus_ops_t nx_gd_sqpi_ops;
extern const nx_memory_window_ops_t nx_gd_sqpi_window_ops;
#ifdef __cplusplus
}
#endif
#endif
