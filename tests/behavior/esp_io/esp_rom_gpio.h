/**
 * \file            esp_rom_gpio.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_ROM_GPIO_H
#define NEXUS_TEST_ESP_ROM_GPIO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define GPIO_MATRIX_CONST_ONE_INPUT 99
void esp_rom_gpio_connect_in_signal(uint32_t, uint32_t, bool);
void esp_rom_gpio_connect_out_signal(uint32_t, uint32_t, bool, bool);
#ifdef __cplusplus
}
#endif
#endif
