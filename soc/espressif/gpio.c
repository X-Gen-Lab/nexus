/**
 * \file            gpio.c
 * \brief           Single-pin typed ports with explicit lifecycle claims.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "hosted.h"
#include "nexus/arch/arch.h"
#include "nexus/espressif/io.h"
#include "pins.h"

static uint64_t s_pins;

/** \brief Called only by the serialized setup/teardown task. */
bool nx_esp_pins_claim(uint64_t mask) {
    if ((s_pins & mask) != 0U) {
        return false;
    }
    s_pins |= mask;
    return true;
}

/** \brief Release only after IDF has disconnected every pin. */
void nx_esp_pins_release(uint64_t mask) {
    s_pins &= ~mask;
}

/** \brief Publish the new latch shadow only after a successful write. */
static nx_result_t write_pin(void* context, uint32_t set, uint32_t reset) {
    nx_esp_gpio_t* state = context;
    if (!state->ready) {
        return NX_ERROR_STATE;
    }
    if ((set & reset) != 0U) {
        return NX_ERROR_INVALID;
    }
    if ((set | reset) == 0U) {
        return NX_SUCCESS;
    }
    if (!state->output || (set | reset) != 1U) {
        return NX_ERROR_PERMISSION;
    }
    if (gpio_set_level(state->pin, set) != ESP_OK) {
        return NX_ERROR_IO;
    }
    state->high = set != 0U;
    return NX_SUCCESS;
}

/** \brief Sample the pad, independently of the output latch. */
static nx_result_t read_pin(const void* context, uint32_t* value) {
    const nx_esp_gpio_t* state = context;
    if (value == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!state->ready) {
        return NX_ERROR_STATE;
    }
    *value = gpio_get_level(state->pin) != 0 ? 1U : 0U;
    return NX_SUCCESS;
}

/** \brief Toggle under the public serialized writer precondition. */
static nx_result_t toggle_pin(void* context, uint32_t mask) {
    nx_esp_gpio_t* state = context;
    return state->high ? write_pin(state, 0U, mask)
                       : write_pin(state, mask, 0U);
}

static const nx_gpio_ops_t s_gpio = {
    .write = write_pin, .read = read_pin, .toggle = toggle_pin};

/** \brief Block further dispatch even if pin reset requires a retry. */
nx_result_t nx_esp_gpio_stop(nx_esp_gpio_t* state) {
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    if (state->owned) {
        state->ready = false;
        if (gpio_reset_pin(state->pin) != ESP_OK) {
            return NX_ERROR_IO;
        }
        nx_esp_pins_release(nx_esp_pin_bit(state->pin));
        state->owned = false;
    }
    return NX_SUCCESS;
}

/** \brief Preload the latch while the output driver is disconnected. */
nx_result_t nx_esp_gpio_init(nx_esp_gpio_t* state, int pin, bool output,
                             bool initial_high) {
    if (state == NULL || !nx_esp_pin_valid(pin, output)) {
        return NX_ERROR_INVALID;
    }
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    const gpio_config_t config = {
        .pin_bit_mask = nx_esp_pin_bit(pin),
        .mode = output ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT,
    };
    if (state->owned || !nx_esp_pins_claim(config.pin_bit_mask)) {
        return NX_ERROR_BUSY;
    }
    *state = (nx_esp_gpio_t){.port = {&s_gpio, state},
                             .pin = pin,
                             .output = output,
                             .high = initial_high,
                             .owned = true};
    if ((output && gpio_set_level(pin, initial_high) != ESP_OK) ||
        gpio_config(&config) != ESP_OK) {
        (void)nx_esp_gpio_stop(state);
        return NX_ERROR_IO;
    }
    state->ready = true;
    return NX_SUCCESS;
}
