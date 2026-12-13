/**
 * \file            counter.c
 * \brief           Single-channel PCNT positive-edge counting
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "lifecycle.h"
#if SOC_PCNT_SUPPORTED
#include "driver/pulse_cnt.h"

static esp_slot_t counter;
static pcnt_unit_handle_t unit;
static pcnt_channel_handle_t channel;
static bool enabled;
static bool running;

nx_result_t nx_esp_pcnt_open(nx_esp_pcnt_t* owner, int pin) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || !nx_esp_pin_valid(pin, false))
        return NX_ERROR_INVALID;
    if (claim(&counter, owner, nx_esp_pin_bit(pin), &owner->retained) !=
        NX_SUCCESS)
        return NX_ERROR_BUSY;
    pcnt_unit_config_t limits = {.low_limit = -32767, .high_limit = 32767};
    pcnt_chan_config_t route = {.edge_gpio_num = pin, .level_gpio_num = -1};
    NX_ESP_TRY(owner, pcnt_new_unit(&limits, &unit));
    NX_ESP_TRY(owner, pcnt_new_channel(unit, &route, &channel));
    NX_ESP_TRY(owner, pcnt_channel_set_edge_action(
                          channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                          PCNT_CHANNEL_EDGE_ACTION_HOLD));
    NX_ESP_TRY(owner, pcnt_unit_enable(unit));
    enabled = true;
    NX_ESP_TRY(owner, pcnt_unit_clear_count(unit));
    NX_ESP_TRY(owner, pcnt_unit_start(unit));
    running = true;
    counter.ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_pcnt_read(nx_esp_pcnt_t* owner, int* count) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&counter, owner))
        return NX_ERROR_STATE;
    if (!count)
        return NX_ERROR_INVALID;
    return sdk_result(&owner->raw, pcnt_unit_get_count(unit, count));
}

nx_result_t nx_esp_pcnt_close(nx_esp_pcnt_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    NX_ESP_STOP(counter, owner);
    if (running) {
        NX_ESP_TRY(owner, pcnt_unit_stop(unit));
        running = false;
    }
    if (enabled) {
        NX_ESP_TRY(owner, pcnt_unit_disable(unit));
        enabled = false;
    }
    if (channel) {
        NX_ESP_TRY(owner, pcnt_del_channel(channel));
        channel = NULL;
    }
    if (unit) {
        NX_ESP_TRY(owner, pcnt_del_unit(unit));
        unit = NULL;
    }
    return release(&counter, &owner->retained, &owner->raw);
}
#else
nx_result_t nx_esp_pcnt_open(nx_esp_pcnt_t* owner, int pin) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    (void)owner;
    (void)pin;
    return NX_ERROR_UNSUPPORTED;
}
nx_result_t nx_esp_pcnt_read(nx_esp_pcnt_t* owner, int* count) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    (void)owner;
    (void)count;
    return NX_ERROR_UNSUPPORTED;
}
nx_result_t nx_esp_pcnt_close(nx_esp_pcnt_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    return owner ? NX_SUCCESS : NX_ERROR_INVALID;
}
#endif
