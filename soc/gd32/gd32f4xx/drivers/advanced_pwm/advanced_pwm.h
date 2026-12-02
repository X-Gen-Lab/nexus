/**
 * \file advanced_pwm.h
 * \brief TIMER0 complementary CH0 and external break on GPIOA.
 * \author Nexus Team
 */
#ifndef NX_GD32_ADVANCED_PWM_H
#define NX_GD32_ADVANCED_PWM_H
#include "nexus/io/advanced_pwm.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t period_ticks, tick_hz, deadtime_ticks;
    uint8_t priority;
    bool active_high, idle_high, idle_complement_high;
} nx_gd_pair_config_t;
typedef struct {
    const nx_gd_pair_config_t* config;
    uint32_t duty, protection, idle, saved_mode, saved_pull, saved_af0,
        saved_af1, saved_latch;
    uint8_t old_priority;
    bool gate, timer, pads, vector, ready, resetting;
    volatile bool fault;
} nx_gd_pair_t;
nx_result_t nx_gd_pair_prepare(nx_gd_pair_t* state,
                               const nx_gd_pair_config_t* config);
nx_result_t nx_gd_pair_close(nx_gd_pair_t* state);
void nx_gd_pair_irq(nx_gd_pair_t* state);
extern const nx_advanced_pwm_ops_t nx_gd_pair_ops;
#ifdef __cplusplus
}
#endif
#endif
