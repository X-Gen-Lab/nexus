/**
 * \file            gd_adc.h
 * \brief           GD32 independent ADC0 single-shot owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_ADC_H
#define NX_GD_ADC_H
#include "nexus/io/adc.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t previous_mode;
    uint32_t previous_pull;
    bool gpio_gate;
    bool adc_gate;
    bool pad;
    bool converter;
    bool calibrated;
    bool open;
} nx_gd_adc_t;
extern const nx_adc_ops_t nx_gd_adc_ops;
nx_result_t nx_gd_adc_prepare(nx_gd_adc_t* state);
nx_result_t nx_gd_adc_recalibrate(nx_gd_adc_t* state);
nx_result_t nx_gd_adc_close(nx_gd_adc_t* state);
#ifdef __cplusplus
}
#endif
#endif
