/**
 * \file            tli.h
 * \brief           GD32F470 TLI one-plane RGB565 panel transport
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_TLI_H
#define NX_GD_TLI_H
#include "../exmc/sdram.h"
#include "nexus/io/display.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t registers;
    uint8_t pin, af;
} nx_gd_tli_pin_t;
typedef struct {
    const nx_gd_tli_pin_t* pins;
    size_t pin_count;
    nx_gd_sdram_graphics_t* memory;
    uint64_t drain_us;
    uint8_t priority;
} nx_gd_tli_config_t;
typedef struct {
    const nx_gd_tli_config_t* config;
    nx_display_request_t* active;
    nx_display_request_t* pending;
    nx_gd_exmc_pad_snapshot_t saved[8];
    nx_time_us_t stage_at;
    nx_result_t fault;
    volatile uint32_t events;
    uint32_t registers[16], saved_lines;
    uint8_t priority[2];
    unsigned phase;
    bool attached, gate, pads, programmed, vectors, live, closing, restoring;
    bool visible, abort_active, abort_pending, frame_reachable;
} nx_gd_tli_t;
nx_result_t nx_gd_tli_admit(nx_gd_tli_t* state,
                            const nx_gd_tli_config_t* config);
nx_result_t nx_gd_tli_prepare(nx_gd_tli_t* state,
                              const nx_gd_tli_config_t* config);
nx_result_t nx_gd_tli_close(nx_gd_tli_t* state);
void nx_gd_tli_irq(nx_gd_tli_t* state);
extern const nx_display_ops_t nx_gd_tli_ops;
#ifdef __cplusplus
}
#endif
#endif
