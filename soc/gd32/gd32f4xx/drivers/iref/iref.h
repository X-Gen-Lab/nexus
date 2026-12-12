/**
 * \file            iref.h
 * \brief           GD32F4xx PB0 programmable current reference owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_IREF_H
#define NX_GD_IREF_H
#include "nexus/io/current_ref.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t previous_mode;
    uint32_t previous_pull;
    uint32_t expected;
    bool gpio_gate;
    bool iref_gate;
    bool pad;
    bool control;
    bool open;
    bool fault;
} nx_gd_iref_t;
nx_result_t nx_gd_iref_ready(const nx_gd_iref_t* state);
nx_result_t nx_gd_iref_fault(nx_gd_iref_t* state);
extern const nx_current_ref_ops_t nx_gd_iref_ops;
nx_result_t nx_gd_iref_prepare_low(nx_gd_iref_t* state);
nx_result_t nx_gd_iref_prepare_high(nx_gd_iref_t* state);
nx_result_t nx_gd_iref_close(nx_gd_iref_t* state);
#ifdef __cplusplus
}
#endif
#endif
