/**
 * \file            pulse_cnt.h
 * \brief           Host fault model for edge counter
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef void* pcnt_unit_handle_t;
typedef void* pcnt_channel_handle_t;
typedef struct {
    int low_limit, high_limit;
} pcnt_unit_config_t;
typedef struct {
    int edge_gpio_num, level_gpio_num;
} pcnt_chan_config_t;
enum { PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD };
#define pcnt_new_unit(c, h)       MODEL_NEW(pcnt_new_unit, c, h)
#define pcnt_new_channel(u, c, h) ((void)(u), MODEL_NEW(pcnt_new_channel, c, h))
#define pcnt_channel_set_edge_action(h, a, b)                                  \
    ((void)(h), MODEL_CALL2(pcnt_channel_set_edge_action, a, b))
#define pcnt_unit_get_count(h, p)                                              \
    (*(p) = 17, MODEL_CALL1(pcnt_unit_get_count, h))
#define pcnt_unit_enable(h)      MODEL_CALL1(pcnt_unit_enable, h)
#define pcnt_unit_start(h)       MODEL_CALL1(pcnt_unit_start, h)
#define pcnt_unit_clear_count(h) MODEL_CALL1(pcnt_unit_clear_count, h)
#define pcnt_unit_stop(h)        MODEL_CALL1(pcnt_unit_stop, h)
#define pcnt_unit_disable(h)     MODEL_CALL1(pcnt_unit_disable, h)
#define pcnt_del_channel(h)      MODEL_CALL1(pcnt_del_channel, h)
#define pcnt_del_unit(h)         MODEL_CALL1(pcnt_del_unit, h)
