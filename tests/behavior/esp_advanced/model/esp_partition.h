/**
 * \file            esp_partition.h
 * \brief           Host fault model for flash partitions
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef struct {
    uint32_t erase_size, size;
    bool readonly, encrypted;
} esp_partition_t;
enum { ESP_PARTITION_TYPE_DATA = 1, ESP_PARTITION_SUBTYPE_DATA_UNDEFINED = 6 };
static inline int esp_partition_find_first_err(int type, int subtype,
                                               const char* label,
                                               const esp_partition_t** out) {
    static const esp_partition_t storage = {.erase_size = 4096, .size = 8192};
    if (type != 1 || subtype != 6 || !label)
        return ESP_ERR_INVALID_ARG;
    *out = &storage;
    return driver_event(__func__);
}
#define esp_partition_write(p, o, d, b)                                        \
    ((void)(p), (void)(d), MODEL_CALL2(esp_partition_write, o, b))
#define esp_partition_read(p, o, d, b)                                         \
    ((void)(p), (void)(d), MODEL_CALL2(esp_partition_read, o, b))
#define esp_partition_erase_range(p, o, b)                                     \
    ((void)(p), MODEL_CALL2(esp_partition_erase_range, o, b))
