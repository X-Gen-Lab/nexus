/**
 * \file            pwm.h
 * \brief           Fixed TIMER2_CH0 and PA6 output ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_PWM_H
#define NX_GD32_PWM_H
#include "gd32f4xx_provider.h"
#include "nexus/io/timer.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t registers, gpio, clock_hz, period_ticks, duty_ticks, tick_hz,
        inactive_latch, pin, channel;
} nx_gd_pwm_config_t;
typedef struct {
    nx_gd32_gpio_state_t pad;
    nx_pwm_state_t state;
    uint32_t saved_af;
    bool gate, programmed, prepared;
} nx_gd_pwm_t;
nx_result_t nx_gd_pwm_prepare(nx_gd_pwm_t* port,
                              const nx_gd_pwm_config_t* config);
nx_result_t nx_gd_pwm_close(nx_gd_pwm_t* port);
extern const nx_pwm_ops_t nx_gd_pwm_ops;
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32_PWM_H */
