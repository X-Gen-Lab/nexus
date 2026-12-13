/**
 * \file            adc.c
 * \brief           ADC1 oneshot and bounded DMA capture
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_adc/adc_continuous.h"
#include "esp_adc/adc_oneshot.h"
#include "lifecycle.h"

static esp_slot_t adc;
static adc_oneshot_unit_handle_t oneshot;
static adc_continuous_handle_t stream;
static adc_channel_t selected;
static bool running;

nx_result_t nx_esp_adc_open(nx_esp_adc_t* owner, int pin, uint32_t hz) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || !nx_esp_pin_valid(pin, false) ||
        (hz && (hz < SOC_ADC_SAMPLE_FREQ_THRES_LOW ||
                hz > SOC_ADC_SAMPLE_FREQ_THRES_HIGH)))
        return NX_ERROR_INVALID;
    adc_unit_t unit;
    adc_channel_t channel;
    NX_ESP_TRY(owner, adc_oneshot_io_to_channel(pin, &unit, &channel));
    if (unit != ADC_UNIT_1)
        return NX_ERROR_UNSUPPORTED;
    if (claim(&adc, owner, nx_esp_pin_bit(pin), &owner->retained) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    selected = channel;
    if (!hz) {
        adc_oneshot_unit_init_cfg_t cfg = {.unit_id = unit};
        adc_oneshot_chan_cfg_t settings = {.atten = ADC_ATTEN_DB_12,
                                           .bitwidth = ADC_BITWIDTH_DEFAULT};
        NX_ESP_TRY(owner, adc_oneshot_new_unit(&cfg, &oneshot));
        NX_ESP_TRY(owner,
                   adc_oneshot_config_channel(oneshot, channel, &settings));
    } else {
        adc_continuous_handle_cfg_t cfg = {.max_store_buf_size = 1024,
                                           .conv_frame_size = 64};
        adc_digi_pattern_config_t pattern = {.unit = ADC_UNIT_1,
                                             .channel = (uint8_t)channel,
                                             .atten = ADC_ATTEN_DB_12,
                                             .bit_width =
                                                 SOC_ADC_DIGI_MAX_BITWIDTH};
        adc_continuous_config_t settings = {.pattern_num = 1,
                                            .adc_pattern = &pattern,
                                            .sample_freq_hz = hz,
                                            .conv_mode =
                                                ADC_CONV_SINGLE_UNIT_1};
        NX_ESP_TRY(owner, adc_continuous_new_handle(&cfg, &stream));
        NX_ESP_TRY(owner, adc_continuous_config(stream, &settings));
        NX_ESP_TRY(owner, adc_continuous_start(stream));
        running = true;
    }
    adc.ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_adc_read(nx_esp_adc_t* owner, int* raw) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&adc, owner) || !oneshot)
        return NX_ERROR_STATE;
    if (!raw)
        return NX_ERROR_INVALID;
    int sample;
    NX_ESP_TRY(owner, adc_oneshot_read(oneshot, selected, &sample));
    *raw = sample;
    return NX_SUCCESS;
}

nx_result_t nx_esp_adc_capture(nx_esp_adc_t* owner, void* data, size_t capacity,
                               size_t* used) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&adc, owner) || !running)
        return NX_ERROR_STATE;
    if (!data || !used || capacity < 64U || capacity > 1024U || capacity % 64U)
        return NX_ERROR_INVALID;
    uint32_t size = 0;
    NX_ESP_TRY(owner,
               adc_continuous_read(stream, data, (uint32_t)capacity, &size, 0));
    *used = size;
    return NX_SUCCESS;
}

nx_result_t nx_esp_adc_close(nx_esp_adc_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    NX_ESP_STOP(adc, owner);
    if (running) {
        NX_ESP_TRY(owner, adc_continuous_stop(stream));
        running = false;
    }
    if (stream) {
        NX_ESP_TRY(owner, adc_continuous_deinit(stream));
        stream = NULL;
    }
    if (oneshot) {
        NX_ESP_TRY(owner, adc_oneshot_del_unit(oneshot));
        oneshot = NULL;
    }
    return release(&adc, &owner->retained, &owner->raw);
}
