/**
 * \file            injected.h
 * \brief           Private F103RB two-rank software-triggered injected ADC1
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_ADC_INJECTED_H
#define NX_STM32F1_ADC_INJECTED_H

#include "drivers/adc/instance.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Reuse ADC1 cold ownership with independent injected group state. */
typedef struct {
    nx_stm32f1_adc_t adc;
    uint16_t scan_ticks;
    bool ready;
    bool faulted;
} nx_stm32f1_adc_injected_t;

extern const nx_adc_ops_t nx_stm32f1_adc_injected_ops;

nx_result_t nx_stm32f1_adc_injected_prepare(nx_stm32f1_adc_injected_t* state,
                                            uint32_t apb2_hz,
                                            uint32_t reference_mv,
                                            uint32_t first, uint32_t second);

nx_result_t nx_stm32f1_adc_injected_close(nx_stm32f1_adc_injected_t* state);

#ifdef __cplusplus
}
#endif
#endif
