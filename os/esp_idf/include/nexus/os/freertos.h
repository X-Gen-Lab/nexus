/**
 * \file            freertos.h
 * \brief           Share notification extensions without Cortex-M config
 * \author          Nexus Team
 */
#ifndef ESP_PLATFORM
#error "This adapter requires ESP-IDF FreeRTOS"
#endif
#include "../../../../freertos/include/nexus/os/freertos.h"
