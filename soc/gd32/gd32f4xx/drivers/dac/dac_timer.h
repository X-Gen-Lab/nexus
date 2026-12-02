/**
 * \file            dac_timer.h
 * \brief           Private DAC0 OUT0 and TIMER5 trigger owner
 * \author          Nexus Team
 */
#ifndef NX_GD32F470_DAC_TIMER_H
#define NX_GD32F470_DAC_TIMER_H
#include "dac.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_gd32_dac_t output;
    uint16_t staged;
    uint8_t timer_effects;
    bool armed;
} nx_gd32_dac_timer_t;

nx_result_t nx_gd32_dac_timer_prepare(nx_gd32_dac_timer_t* state,
                                      const nx_gd32_dac_config_t* config);
nx_result_t nx_gd32_dac_timer_close(nx_gd32_dac_timer_t* state);
extern const nx_dac_ops_t nx_gd32_dac_timer_ops;
#ifdef __cplusplus
}
#endif
#endif
