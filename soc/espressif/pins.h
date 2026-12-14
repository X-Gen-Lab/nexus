/**
 * \file            pins.h
 * \brief           Serialized setup claims shared between GPIO and UART1.
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_PINS_H
#define NEXUS_ESP_PINS_H
#include "driver/gpio.h"
#include <stdbool.h>
#include <stdint.h>

/** \brief Bound the shift before IDF evaluates its validity mask. */
static inline bool nx_esp_pin_valid(int pin, bool output) {
    return pin >= 0 && pin < 64 && GPIO_IS_VALID_GPIO(pin) &&
           (!output || GPIO_IS_VALID_OUTPUT_GPIO(pin));
}

/** \brief Only for pins that have passed nx_esp_pin_valid. */
static inline uint64_t nx_esp_pin_bit(int pin) {
    return UINT64_C(1) << (unsigned)pin;
}

/** \brief Single lifecycle executor claims or releases a complete route. */
bool nx_esp_pins_claim(uint64_t mask);
void nx_esp_pins_release(uint64_t mask);
#endif
