/**
 * \file            time.c
 * \brief           Monotonic microseconds since ESP-IDF startup.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "esp_timer.h"

nx_time_us_t nx_time_now_us(void) {
    return (nx_time_us_t)esp_timer_get_time();
}
