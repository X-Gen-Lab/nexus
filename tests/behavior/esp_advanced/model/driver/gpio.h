/**
 * \file            gpio.h
 * \brief           Host fault model for driver primitives and GPIO
 * \author          Nexus Team
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef int esp_err_t;
enum {
    ESP_OK = 0,
    ESP_ERR_NO_MEM = 1,
    ESP_ERR_TIMEOUT,
    ESP_ERR_INVALID_ARG,
    ESP_ERR_NOT_SUPPORTED
};
#define GPIO_IS_VALID_GPIO(pin)        ((pin) < 32)
#define GPIO_IS_VALID_OUTPUT_GPIO(pin) ((pin) < 30)
int driver_event(const char* name);
static inline int model_new(const char* name, void** out) {
    int result = driver_event(name);
    if (result == 0)
        *out = (void*)out;
    return result;
}
#define MODEL_CALL1(name, a)    ((void)(a), driver_event(#name))
#define MODEL_CALL2(name, a, b) ((void)(a), (void)(b), driver_event(#name))
#define MODEL_NEW(name, a, b)   ((void)(a), model_new(#name, b))
#define gpio_reset_pin(pin)     MODEL_CALL1(gpio_reset_pin, pin)
