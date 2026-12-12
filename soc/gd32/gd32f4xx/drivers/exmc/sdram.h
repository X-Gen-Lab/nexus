/**
 * \file            sdram.h
 * \brief           Liangshan U2 W9825G6KH-6I SDRAM device zero owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_SDRAM_H
#define NX_GD_SDRAM_H
#include "exmc.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const nx_gd_exmc_pin_t* pins;
    size_t pin_count;
    uintptr_t address;
    size_t bytes;
    bool shared_graphics;
} nx_gd_sdram_config_t;
/* One serialized task owns all commands and the shared refresh counter. */
typedef struct {
    const nx_gd_sdram_config_t* config;
    nx_memory_window_lease_t* loan;
    uint64_t epoch, clock_at;
    const void* graphics_consumer;
    nx_gd_exmc_pad_snapshot_t saved[5];
    uint32_t saved_dqm;
    unsigned phase;
    bool syscfg, exmc, exclusive, pads, dqm, parked, live, scanout_reserved;
} nx_gd_sdram_t;

typedef struct {
    nx_gd_sdram_t* owner;
    unsigned fence_phase;
    uint64_t parked_at;
} nx_gd_sdram_graphics_t;
nx_result_t nx_gd_sdram_graphics_acquire(nx_gd_sdram_graphics_t* binding,
                                         const void* consumer);
bool nx_gd_sdram_graphics_ready(const nx_gd_sdram_graphics_t* binding,
                                const void* consumer);
nx_result_t nx_gd_sdram_graphics_begin(nx_gd_sdram_graphics_t* binding,
                                       const void* consumer);
void nx_gd_sdram_graphics_end(nx_gd_sdram_graphics_t* binding,
                              const void* consumer);
nx_result_t nx_gd_sdram_graphics_fence(nx_gd_sdram_graphics_t* binding,
                                       const void* consumer);
nx_result_t nx_gd_sdram_graphics_release(nx_gd_sdram_graphics_t* binding,
                                         const void* consumer);
nx_result_t nx_gd_sdram_prepare(nx_gd_sdram_t* owner,
                                const nx_gd_sdram_config_t* config);
nx_result_t nx_gd_sdram_stop(nx_gd_sdram_t* owner);
extern const nx_external_bus_ops_t nx_gd_sdram_ops;
extern const nx_memory_window_ops_t nx_gd_sdram_window_ops;
#ifdef __cplusplus
}
#endif
#endif
