/**
 * \file            group.h
 * \brief           Private F103RB TIM3 coherent two-channel PWM owner
 * \author          Nexus Team
 */
#ifndef NX_STM32F1_PWM_GROUP_H
#define NX_STM32F1_PWM_GROUP_H

#include "drivers/gpio/instance.h"
#include "nexus/io/pwm_group.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief HSI8 timer and default PA6/PA7 wiring are fixed by the binding. */
typedef struct {
    uint32_t tick_hz;
    uint16_t period_ticks;
    uint8_t poll_limit;
} nx_stm32f1_pwm_group_config_t;

/** \brief One cold GPIO and timer receipt with retryable fault state. */
typedef struct {
    const nx_stm32f1_pwm_group_config_t* config;
    nx_stm32f1_pads_t pads;
    uint8_t effects;
} nx_stm32f1_pwm_group_t;

extern const nx_pwm_group_ops_t nx_stm32f1_pwm_group_ops;

nx_result_t
nx_stm32f1_pwm_group_prepare(nx_stm32f1_pwm_group_t* state,
                             const nx_stm32f1_pwm_group_config_t* config);
nx_result_t nx_stm32f1_pwm_group_close(nx_stm32f1_pwm_group_t* state);

#ifdef __cplusplus
}
#endif
#endif
