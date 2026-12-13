/**
 * \file            ledc.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_DRIVER_LEDC_H
#define NEXUS_TEST_DRIVER_LEDC_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "esp_err.h"
#define LEDC_LOW_SPEED_MODE 1
#define LEDC_CHANNEL_0      0
#define LEDC_TIMER_0        0
#define LEDC_TIMER_10_BIT   10
#define LEDC_AUTO_CLK       0
typedef struct {
    int speed_mode, duty_resolution, timer_num, freq_hz, clk_cfg;
    bool deconfigure;
} ledc_timer_config_t;
typedef struct {
    int gpio_num, speed_mode, channel, timer_sel, duty, hpoint;
    bool deconfigure;
} ledc_channel_config_t;
int ledc_timer_config(const ledc_timer_config_t*);
int ledc_timer_pause(int, int);
int ledc_channel_config(const ledc_channel_config_t*);
int ledc_stop(int, int, uint32_t);
int ledc_set_duty(int, int, uint32_t);
int ledc_update_duty(int, int);
#ifdef __cplusplus
}
#endif
#endif
