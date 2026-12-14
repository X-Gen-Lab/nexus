/**
 * \file            mcpwm_prelude.h
 * \brief           Host fault model for PWM output and timer stop
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef void* mcpwm_timer_handle_t;
typedef void* mcpwm_oper_handle_t;
typedef void* mcpwm_cmpr_handle_t;
typedef void* mcpwm_gen_handle_t;
typedef int mcpwm_timer_event_data_t;
enum {
    MCPWM_TIMER_CLK_SRC_DEFAULT,
    MCPWM_TIMER_COUNT_MODE_UP,
    MCPWM_TIMER_START_NO_STOP,
    MCPWM_TIMER_STOP_EMPTY
};
typedef struct {
    int clk_src, resolution_hz, count_mode, period_ticks;
} mcpwm_timer_config_t;
typedef struct {
    int group_id;
} mcpwm_operator_config_t;
typedef struct {
    struct {
        bool update_cmp_on_tez;
    } flags;
} mcpwm_comparator_config_t;
typedef struct {
    int gen_gpio_num;
} mcpwm_generator_config_t;
typedef struct {
    bool (*on_stop)(void*, const int*, void*);
} mcpwm_timer_event_callbacks_t;
static mcpwm_timer_event_callbacks_t model_callbacks;
static inline int mcpwm_timer_register_event_callbacks(
    void* timer_handle, const mcpwm_timer_event_callbacks_t* callbacks,
    void* data) {
    if (!timer_handle || data)
        return ESP_ERR_INVALID_ARG;
    model_callbacks = *callbacks;
    return driver_event(__func__);
}
static inline int mcpwm_timer_start_stop(void* timer_handle, int cmd) {
    int result = driver_event(__func__);
    if (!result && cmd == MCPWM_TIMER_STOP_EMPTY)
        model_callbacks.on_stop(timer_handle, NULL, NULL);
    return result;
}
#define mcpwm_new_timer(c, h)    MODEL_NEW(mcpwm_new_timer, c, h)
#define mcpwm_new_operator(c, h) MODEL_NEW(mcpwm_new_operator, c, h)
#define mcpwm_new_comparator(op, c, h)                                         \
    ((void)(op), MODEL_NEW(mcpwm_new_comparator, c, h))
#define mcpwm_new_generator(op, c, h)                                          \
    ((void)(op), MODEL_NEW(mcpwm_new_generator, c, h))
#define mcpwm_generator_set_force_level(h, l, hold)                            \
    ((void)(h), MODEL_CALL2(mcpwm_generator_set_force_level, l, hold))
#define mcpwm_generator_set_action_on_compare_event(h, a)                      \
    MODEL_CALL1(mcpwm_generator_set_action_on_compare_event, h)
#define mcpwm_generator_set_action_on_timer_event(h, a)                        \
    MODEL_CALL1(mcpwm_generator_set_action_on_timer_event, h)
#define mcpwm_operator_connect_timer(h, t)                                     \
    MODEL_CALL2(mcpwm_operator_connect_timer, h, t)
#define mcpwm_comparator_set_compare_value(h, v)                               \
    MODEL_CALL2(mcpwm_comparator_set_compare_value, h, v)
#define mcpwm_del_timer(h)      MODEL_CALL1(mcpwm_del_timer, h)
#define mcpwm_del_operator(h)   MODEL_CALL1(mcpwm_del_operator, h)
#define mcpwm_del_comparator(h) MODEL_CALL1(mcpwm_del_comparator, h)
#define mcpwm_del_generator(h)  MODEL_CALL1(mcpwm_del_generator, h)
#define mcpwm_timer_enable(h)   MODEL_CALL1(mcpwm_timer_enable, h)
#define mcpwm_timer_disable(h)  MODEL_CALL1(mcpwm_timer_disable, h)
