/**
 * \file finite.h
 * \brief GD32F470 ADC0 hardware-counted timer and DMA block ownership
 * \author Nexus Team
 */
#ifndef NX_GD_ADC_FINITE_H
#define NX_GD_ADC_FINITE_H
#include "gd_adc.h"
#include "nexus/io/dma.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const nx_dma_memory_region_t* regions;
    size_t region_count;
    uint8_t priority;
} nx_gd_adc_finite_config_t;
typedef struct {
    nx_gd_adc_t adc;
    const nx_gd_adc_finite_config_t* config;
    nx_stream_t* stream;
    nx_stream_fill_t fill;
    nx_time_us_t deadline;
    uint32_t period, events, original_car;
    nx_result_t result;
    uint8_t old_priority;
    bool timer_gate, timer_owned, priority, irq, programmed, withdrawing, armed,
        stopping;
} nx_gd_adc_finite_t;
extern const nx_adc_ops_t nx_gd_adc_finite_ops;
nx_result_t nx_gd_adc_finite_prepare(nx_gd_adc_finite_t*,
                                     const nx_gd_adc_finite_config_t*);
nx_result_t nx_gd_adc_finite_close(nx_gd_adc_finite_t*);
void nx_gd_adc_finite_irq(nx_gd_adc_finite_t*);
#ifdef __cplusplus
}
#endif
#endif
