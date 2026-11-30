/**
 * \file            continuous.h
 * \brief           F103RB periodic ADC1 acquisition with circular DMA staging
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_ADC_CONTINUOUS_H
#define NX_STM32F1_ADC_CONTINUOUS_H

#include "drivers/adc/instance.h"
#include "nexus/io/dma.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    NX_STM32F1_ADC_SCANS_PER_BLOCK = 8U,
    NX_STM32F1_ADC_CONTINUOUS_RANKS = 2U,
    NX_STM32F1_ADC_HALF =
        NX_STM32F1_ADC_SCANS_PER_BLOCK * NX_STM32F1_ADC_CONTINUOUS_RANKS
};

/** \brief One fixed ADC1/TIM3/DMA1_CH1 hardware owner. */
typedef struct {
    nx_stm32f1_adc_t adc;
    nx_stream_t* stream;
    volatile uint16_t stage[2U * NX_STM32F1_ADC_HALF];
    nx_result_t fault;
    uint16_t scan_ticks;
    uint8_t effects;
    uint8_t priority;
    uint8_t previous_priority;
    bool second_half;
} nx_stm32f1_adc_continuous_t;

extern const nx_adc_ops_t nx_stm32f1_adc_continuous_ops;

nx_result_t nx_stm32f1_adc_continuous_prepare(
    nx_stm32f1_adc_continuous_t* state, uint32_t apb2_hz, uint32_t reference_mv,
    uint32_t first, uint32_t second, const nx_dma_memory_region_t* regions,
    size_t region_count, uint32_t priority);

nx_result_t nx_stm32f1_adc_continuous_close(nx_stm32f1_adc_continuous_t* state);

void nx_stm32f1_adc_continuous_irq(nx_stm32f1_adc_continuous_t* state);

#ifdef __cplusplus
}
#endif
#endif
