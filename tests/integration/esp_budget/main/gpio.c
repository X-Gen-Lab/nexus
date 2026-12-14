/**
 * \file            gpio.c
 * \brief           One input pin on the reviewed DevKitM-1.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/espressif/io.h"
#include "sdkconfig.h"

#if !CONFIG_IDF_TARGET_ESP32C3
#error "This GPIO workload requires the C3 DevKitM-1 example assembly"
#endif

static nx_esp_gpio_t pin;
static volatile uint32_t observation;

/** \brief Sample the board example's GPIO3 without driving it. */
void app_main(void) {
    if (nx_esp_gpio_init(&pin, 3, false, false) == NX_SUCCESS) {
        uint32_t sample;
        if (nx_gpio_port_read(&pin.port, &sample) == NX_SUCCESS) {
            observation = sample;
        }
    }
    if (pin.owned) {
        (void)nx_esp_gpio_stop(&pin);
    }
}
