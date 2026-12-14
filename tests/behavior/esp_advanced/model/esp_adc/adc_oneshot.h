/**
 * \file            adc_oneshot.h
 * \brief           Host fault model for ADC1 conversion
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef void* adc_oneshot_unit_handle_t;
typedef int adc_unit_t;
typedef int adc_channel_t;
enum { ADC_UNIT_1 = 0, ADC_ATTEN_DB_12 = 3, ADC_BITWIDTH_DEFAULT = 0 };
typedef struct {
    int unit_id;
} adc_oneshot_unit_init_cfg_t;
typedef struct {
    int atten, bitwidth;
} adc_oneshot_chan_cfg_t;
static inline int adc_oneshot_io_to_channel(int pin, int* unit, int* channel) {
    *unit = ADC_UNIT_1;
    *channel = pin;
    return driver_event(__func__);
}
static inline int adc_oneshot_read(void* handle, int channel, int* raw) {
    if (!handle || channel < 0)
        return ESP_ERR_INVALID_ARG;
    *raw = 42;
    return driver_event(__func__);
}
#define adc_oneshot_new_unit(c, h) MODEL_NEW(adc_oneshot_new_unit, c, h)
#define adc_oneshot_config_channel(h, ch, c)                                   \
    ((void)(ch), MODEL_CALL2(adc_oneshot_config_channel, h, c))
#define adc_oneshot_del_unit(h) MODEL_CALL1(adc_oneshot_del_unit, h)
