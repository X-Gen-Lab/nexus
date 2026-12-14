/**
 * \file            exti.c
 * \brief           Hosted EXTI provider.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "freertos/FreeRTOS.h"
#include "hosted.h"
#include "nexus/arch/critical.h"
#include "pins.h"

/** \brief Capture one coalesced sample and stop accepting after first loss. */
static void capture(void* context) {
    nx_esp_exti_t* state = context;
    nx_time_us_t now = nx_time_now_us();
    bool high = gpio_get_level(state->pin) != 0;
    nx_arch_critical_enter();
    if (!state->lost) {
        if (state->used == 8U) {
            state->lost = true;
            state->loss_time = now;
        } else {
            size_t index = (state->first + state->used) % 8U;
            state->queue[index] =
                (nx_exti_event_t){now, NX_EXTI_EVENT_COALESCED,
                                  high ? NX_EXTI_RISING : NX_EXTI_FALLING};
            ++state->used;
        }
    }
    nx_arch_critical_exit();
}

/** \brief Publish the loss boundary before permitting later captures. */
static nx_result_t read_events(void* context, nx_exti_event_t* events,
                               size_t capacity, size_t* count) {
    nx_esp_exti_t* state = context;
    if (!events || !count || capacity == 0U)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    size_t copied = 0;
    nx_arch_critical_enter();
    while (state->used && copied < capacity) {
        events[copied++] = state->queue[state->first];
        state->first = (state->first + 1U) % 8U;
        --state->used;
    }
    if (state->lost && copied < capacity) {
        events[copied++] = (nx_exti_event_t){.timestamp_us = state->loss_time,
                                             .flags = NX_EXTI_EVENT_LOSS};
        state->lost = false;
    }
    nx_arch_critical_exit();
    *count = copied;
    return copied ? NX_SUCCESS : NX_ERROR_EMPTY;
}

/** \brief Sample the actual pad without consuming an event. */
static nx_result_t level(const void* context, bool* high) {
    const nx_esp_exti_t* state = context;
    if (!high)
        return NX_ERROR_INVALID;
    if (!state->ready)
        return NX_ERROR_STATE;
    *high = gpio_get_level(state->pin) != 0;
    return NX_SUCCESS;
}

/** \brief Same pinned task as install joins the local ISR before release. */
nx_result_t nx_esp_exti_stop(nx_esp_exti_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->owned)
        return NX_SUCCESS;
    if (state->cpu != xPortGetCoreID())
        return NX_ERROR_CONTEXT;
    state->ready = false;
    if (state->attached) {
        if (gpio_intr_disable(state->pin) != ESP_OK ||
            gpio_isr_handler_remove(state->pin) != ESP_OK)
            return NX_ERROR_IO;
        state->attached = false;
    }
    if (state->installed) {
        if (gpio_uninstall_isr_service() != ESP_OK)
            return NX_ERROR_IO;
        state->installed = false;
    }
    if (gpio_reset_pin(state->pin) != ESP_OK)
        return NX_ERROR_IO;
    nx_esp_pins_release(nx_esp_pin_bit(state->pin));
    state->owned = false;
    return NX_SUCCESS;
}

/** \brief Forward the public port stop to its typed owner. */
static nx_result_t stop(void* context) {
    return nx_esp_exti_stop(context);
}
static const nx_exti_ops_t s_ops = {
    .read = read_events, .level = level, .stop = stop};

/** \brief Reserve a dedicated GPIO ISR service, never take over an existing
 * one. */
nx_result_t nx_esp_exti_init(nx_esp_exti_t* state, int pin) {
    if (!state || !nx_esp_pin_valid(pin, false))
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (state->owned || !nx_esp_pins_claim(nx_esp_pin_bit(pin)))
        return NX_ERROR_BUSY;
    *state = (nx_esp_exti_t){.owned = true,
                             .pin = pin,
                             .cpu = xPortGetCoreID(),
                             .port = {&s_ops, state}};
    const gpio_config_t config = {.pin_bit_mask = nx_esp_pin_bit(pin),
                                  .mode = GPIO_MODE_INPUT};
    if (gpio_install_isr_service(0) != ESP_OK) {
        nx_esp_pins_release(nx_esp_pin_bit(pin));
        state->owned = false;
        return NX_ERROR_BUSY;
    }
    state->installed = true;
    if (gpio_config(&config) != ESP_OK ||
        gpio_set_intr_type(pin, GPIO_INTR_ANYEDGE) != ESP_OK ||
        gpio_isr_handler_add(pin, capture, state) != ESP_OK) {
        (void)nx_esp_exti_stop(state);
        return NX_ERROR_IO;
    }
    state->attached = true;
    state->ready = true;
    return NX_SUCCESS;
}
