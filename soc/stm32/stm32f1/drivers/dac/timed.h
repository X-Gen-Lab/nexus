/**
 * \file            timed.h
 * \brief           Private F103ZE DAC1 one-pulse TIM6 trigger owner
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_DAC_TIMED_H
#define NX_STM32F1_DAC_TIMED_H

#include "drivers/dac/instance.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief A single staged raw code, with no caller memory reference. */
typedef struct {
    nx_stm32f1_dac_t dac;
    nx_time_us_t pulse_started;
    uint16_t reload;
    uint16_t expected;
    uint8_t effects;
} nx_stm32f1_dac_timed_t;

extern const nx_dac_ops_t nx_stm32f1_dac_timed_ops;

nx_result_t nx_stm32f1_dac_timed_prepare(nx_stm32f1_dac_timed_t* state,
                                         uint16_t idle, bool buffered);
nx_result_t nx_stm32f1_dac_timed_close(nx_stm32f1_dac_timed_t* state);

#ifdef __cplusplus
}
#endif
#endif
