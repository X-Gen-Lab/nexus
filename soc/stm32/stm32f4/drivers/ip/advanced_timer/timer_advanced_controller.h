/**
 * \file            timer_advanced_controller.h
 * \brief           Optional static timer storage and immutable cold facts
 * \author          Nexus Team
 */
#ifndef NX_TIMER_ADVANCED_CONTROLLER_H
#define NX_TIMER_ADVANCED_CONTROLLER_H
#include "nexus/io/advanced_pwm.h"
#include "nexus/io/timer_capture.h"
#include "timer_capture/controller.h"
/**
 * \brief Fixed complementary pair and exact hardware break/deadtime policy.
 * \note break_input is the actual GPIO input data register of a reviewed
 *       silicon route; one-bit mask and polarity come from cold assembly.
 *       Assembly owns both AF outputs, BKIN, clock and shared vector leases.
 *       tDTS uses timer_hz with CKD zero, independent of PSC. Only data is
 *       caller owned; hardware may force MOE low asynchronously.
 */
typedef struct {
    const volatile uint32_t* break_input;
    uint32_t break_mask;
    uint32_t timer_hz;
    uint32_t tick_hz;
    uint32_t period_ticks;
    uint32_t deadtime_ticks;
    bool break_active_high;
    bool idle_high;
    bool idle_complement_high;
    bool exclusive;
    uint8_t channel; /**< Exact CH1--CH3 complementary pair, never CH4. */
} nx_advanced_pwm_config_t;
/**
 * \brief Static selected-mode control; default PWM storage is unchanged.
 * \note config is the acquired-session marker, initialized the ready marker.
 *       Failed cold construction retains the immutable config through cleanup.
 *       Assembly stops any acquired session, joins its publisher, releases
 *       this control, then proves Board inactive levels before giving up pins.
 */
typedef struct {
    const nx_advanced_pwm_config_t* config;
    uint32_t duty_ticks;
    bool initialized;
    bool fault;
} nx_advanced_pwm_controller_t;
#endif
