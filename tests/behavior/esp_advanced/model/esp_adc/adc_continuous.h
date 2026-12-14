/**
 * \file            adc_continuous.h
 * \brief           Host fault model for ADC continuous mode
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef void* adc_continuous_handle_t;
typedef struct {
    uint32_t max_store_buf_size, conv_frame_size;
} adc_continuous_handle_cfg_t;
typedef struct {
    int unit, channel, atten, bit_width;
} adc_digi_pattern_config_t;
typedef struct {
    int pattern_num;
    adc_digi_pattern_config_t* adc_pattern;
    uint32_t sample_freq_hz;
    int conv_mode;
} adc_continuous_config_t;
enum { ADC_CONV_SINGLE_UNIT_1 = 1 };
#define adc_continuous_new_handle(c, h)                                        \
    MODEL_NEW(adc_continuous_new_handle, c, h)
#define adc_continuous_config(h, c) MODEL_CALL2(adc_continuous_config, h, c)
#define adc_continuous_start(h)     MODEL_CALL1(adc_continuous_start, h)
#define adc_continuous_stop(h)      MODEL_CALL1(adc_continuous_stop, h)
#define adc_continuous_deinit(h)    MODEL_CALL1(adc_continuous_deinit, h)
static inline int adc_continuous_read(void* handle, void* data,
                                      uint32_t capacity, uint32_t* size,
                                      uint32_t timeout) {
    if (!handle || !data || capacity < 64U || timeout)
        return ESP_ERR_INVALID_ARG;
    *size = 64;
    return driver_event(__func__);
}
