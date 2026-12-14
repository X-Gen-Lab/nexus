/**
 * \file            pwm.c
 * \brief           Hosted PWM provider.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/ledc.h"
#include "hosted.h"
#include "pins.h"

static bool s_owned;

/** \brief A failed split update closes admission until full teardown. */
static nx_result_t apply(nx_esp_pwm_t* state, uint32_t duty) {
    if (ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty) != ESP_OK ||
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0) != ESP_OK) {
        state->ready = false;
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}

/** \brief Stage one duty without reconfiguring the shared timer. */
static nx_result_t set(void* context, uint32_t period, uint32_t duty) {
    nx_esp_pwm_t* state = context;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    if (period != 1024U || duty > period)
        return NX_ERROR_INVALID;
    if (state->value.running && apply(state, duty) != NX_SUCCESS)
        return NX_ERROR_IO;
    state->value.duty_ticks = duty;
    return NX_SUCCESS;
}

/** \brief Re-enable the selected channel at its previously staged duty. */
static nx_result_t start(void* context) {
    nx_esp_pwm_t* state = context;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    if (apply(state, state->value.duty_ticks) != NX_SUCCESS)
        return NX_ERROR_IO;
    state->value.running = true;
    return NX_SUCCESS;
}

/** \brief Keep the static reservation and drive inactive low. */
static nx_result_t stop(void* context) {
    nx_esp_pwm_t* state = context;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    if (ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0) != ESP_OK) {
        state->ready = false;
        return NX_ERROR_IO;
    }
    state->value.running = false;
    return NX_SUCCESS;
}

/** \brief Return the last fully staged value. */
static nx_result_t snapshot(const void* context, nx_pwm_state_t* out) {
    const nx_esp_pwm_t* state = context;
    if (!out)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    *out = state->value;
    return NX_SUCCESS;
}
static const nx_pwm_ops_t s_ops = {
    .set = set, .start = start, .stop = stop, .state = snapshot};

/** \brief Withdraw the channel before deconfiguring its dedicated timer. */
nx_result_t nx_esp_pwm_stop(nx_esp_pwm_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->owned)
        return NX_SUCCESS;
    state->ready = false;
    if (state->channel) {
        const ledc_channel_config_t config = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = LEDC_CHANNEL_0,
            .deconfigure = true,
        };
        if (ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0) != ESP_OK ||
            ledc_channel_config(&config) != ESP_OK) {
            return NX_ERROR_IO;
        }
        state->channel = false;
    }
    if (state->timer) {
        const ledc_timer_config_t config = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                            .timer_num = LEDC_TIMER_0,
                                            .deconfigure = true};
        if (ledc_timer_pause(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0) != ESP_OK ||
            ledc_timer_config(&config) != ESP_OK)
            return NX_ERROR_IO;
        state->timer = false;
    }
    if (gpio_reset_pin(state->pin) != ESP_OK)
        return NX_ERROR_IO;
    nx_esp_pins_release(nx_esp_pin_bit(state->pin));
    state->owned = false;
    s_owned = false;
    return NX_SUCCESS;
}

/** \brief Low-speed LEDC timer 0/channel 0, ten-bit duty at nominal 1 kHz. */
nx_result_t nx_esp_pwm_init(nx_esp_pwm_t* state, int pin) {
    if (!state || !nx_esp_pin_valid(pin, true))
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (state->owned || s_owned || !nx_esp_pins_claim(nx_esp_pin_bit(pin)))
        return NX_ERROR_BUSY;
    s_owned = true;
    *state =
        (nx_esp_pwm_t){.owned = true,
                       .pin = pin,
                       .port = {&s_ops, state},
                       .value = {.period_ticks = 1024U, .tick_hz = 1024000U}};
    const ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                       .duty_resolution = LEDC_TIMER_10_BIT,
                                       .timer_num = LEDC_TIMER_0,
                                       .freq_hz = 1000,
                                       .clk_cfg = LEDC_AUTO_CLK};
    const ledc_channel_config_t channel = {.gpio_num = pin,
                                           .speed_mode = LEDC_LOW_SPEED_MODE,
                                           .channel = LEDC_CHANNEL_0,
                                           .timer_sel = LEDC_TIMER_0,
                                           .duty = 0,
                                           .hpoint = 0};
    state->timer = ledc_timer_config(&timer) == ESP_OK;
    state->channel = state->timer && ledc_channel_config(&channel) == ESP_OK;
    state->ready = state->channel;
    if (!state->ready || stop(state) != NX_SUCCESS) {
        (void)nx_esp_pwm_stop(state);
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}
