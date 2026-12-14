/**
 * \file            backend_storage.h
 * \brief           Share the static adapter layout without Cortex-M config
 * \author          Nexus Team
 */
#ifndef ESP_PLATFORM
#error "This storage layout requires ESP-IDF FreeRTOS"
#endif
#include "../../../../../freertos/include/nexus/os/detail/backend_storage.h"
