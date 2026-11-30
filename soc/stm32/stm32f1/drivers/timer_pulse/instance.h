/**
 * \file            instance.h
 * \brief           Exact F103 TIM1 and TIM3 CH1 one-pulse bindings.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_TIMER_PULSE_INSTANCE_H
#define NEXUS_STM32F1_TIMER_PULSE_INSTANCE_H

#include "drivers/gpio/instance.h"
#include "nexus/io/timer_pulse.h"

#ifdef __cplusplus
extern "C" {
#endif

struct nx_stm32f1_pulse_hardware;

/** \brief One cold timer, pad and vector with a complete request borrow. */
typedef struct {
    const struct nx_stm32f1_pulse_hardware* hardware;
    nx_stm32f1_pads_t pads;
    nx_timer_pulse_request_t* active;
    nx_time_us_t observed_at;
    uint32_t period_ticks;
    nx_result_t result;
    uint8_t saved_priority;
    uint8_t effects;
    bool triggered;
} nx_stm32f1_timer_pulse_t;

/** \brief TIM1 publishes the final update. Selected TIM3 may consume ITR0. */
nx_result_t nx_stm32f1_timer_pulse_prepare(nx_stm32f1_timer_pulse_t* state,
                                           TIM_TypeDef* timer, bool triggered,
                                           uint32_t tick_hz, uint32_t period,
                                           uint32_t priority);
nx_result_t nx_stm32f1_timer_pulse_close(nx_stm32f1_timer_pulse_t* state);
void nx_stm32f1_timer_pulse_irq(nx_stm32f1_timer_pulse_t* state);

extern const nx_timer_pulse_ops_t nx_stm32f1_timer_pulse_ops;

#ifdef __cplusplus
}
#endif
#endif
