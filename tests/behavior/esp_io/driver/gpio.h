/**
 * \file            gpio.h
 * \brief           Host model of IDF digital pin operations.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_GPIO_H
#define NEXUS_TEST_ESP_GPIO_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "esp_err.h"
#define GPIO_MODE_OUTPUT  2
#define GPIO_INTR_ANYEDGE 3
int gpio_install_isr_service(int);
int gpio_uninstall_isr_service(void);
int gpio_isr_handler_add(int, void (*)(void*), void*);
int gpio_isr_handler_remove(int);
int gpio_set_intr_type(int, int);
int gpio_intr_disable(int);
#define GPIO_IS_VALID_GPIO(pin)        ((pin) >= 0 && (pin) < 40)
#define GPIO_IS_VALID_OUTPUT_GPIO(pin) ((pin) >= 0 && (pin) < 34)
#define GPIO_MODE_INPUT                1
#define GPIO_MODE_INPUT_OUTPUT         3
typedef struct {
    uint64_t pin_bit_mask;
    int mode;
} gpio_config_t;
int gpio_config(const gpio_config_t* config);
int gpio_set_level(int pin, uint32_t level);
int gpio_get_level(int pin);
int gpio_reset_pin(int pin);
#ifdef __cplusplus
}
#endif
#endif
