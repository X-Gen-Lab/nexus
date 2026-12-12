/**
 * \file            exmc.h
 * \brief           Private GD32 EXMC single SRAM bank owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_EXMC_H
#define NX_GD_EXMC_H
#include "gd32f4xx_gpio.h"
#include "nexus/io/external_bus.h"
#include "nexus/io/memory_window.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t registers;
    uint8_t pin;
} nx_gd_exmc_pin_t;

typedef struct {
    uint8_t address_setup, address_hold, data_setup, bus_turn;
} nx_gd_exmc_timing_t;

typedef struct {
    const nx_gd_exmc_pin_t* pins;
    size_t pin_count;
    uintptr_t address;
    size_t bytes;
    nx_gd_exmc_timing_t timing;
} nx_gd_exmc_config_t;

typedef struct {
    uint32_t mode, type, speed, pull, af[2];
} nx_gd_exmc_pad_snapshot_t;

typedef struct {
    const nx_gd_exmc_config_t* config;
    nx_memory_window_lease_t* loan;
    uint64_t epoch;
    nx_gd_exmc_pad_snapshot_t saved[4];
    uint32_t owned_gpio;
    bool syscfg, exmc, exclusive, pads, registers, live;
} nx_gd_exmc_t;

nx_result_t nx_gd_exmc_prepare(nx_gd_exmc_t* state,
                               const nx_gd_exmc_config_t* config);
nx_result_t nx_gd_exmc_stop(nx_gd_exmc_t* state);
extern const nx_external_bus_ops_t nx_gd_exmc_ops;
extern const nx_memory_window_ops_t nx_gd_exmc_window_ops;
#ifdef __cplusplus
}
#endif
#endif
