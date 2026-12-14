/**
 * \file            esp_memory_utils.h
 * \brief           Address-only model with a shorter DMA window
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_MEMORY_UTILS_H
#define NEXUS_TEST_ESP_MEMORY_UTILS_H

#include <stdbool.h>
#include <stdint.h>

static inline bool esp_ptr_in_dram(const void* p) {
    return (uintptr_t)p >= 0x1000U && (uintptr_t)p < 0x2000U;
}
#define CONFIG_IDF_TARGET_ESP32S3 1
#define CONFIG_SPIRAM             1
static inline bool esp_ptr_external_ram(const void* p) {
    return (uintptr_t)p >= 0x3000U && (uintptr_t)p < 0x3100U;
}
static inline bool esp_ptr_in_iram(const void* p) {
    return (uintptr_t)p >= 0x4000U && (uintptr_t)p < 0x4100U;
}
static inline bool esp_ptr_executable(const void* p) {
    return esp_ptr_in_iram(p) || (uintptr_t)p == 0x4100U;
}
static inline bool esp_ptr_in_rtc_slow(const void* p) {
    return (uintptr_t)p >= 0x5000U && (uintptr_t)p < 0x5100U;
}
static inline bool esp_ptr_internal(const void* p) {
    /* C3 IRAM is outside the SDK internal data window. */
    return esp_ptr_in_dram(p) || esp_ptr_in_rtc_slow(p);
}
static inline bool esp_ptr_byte_accessible(const void* p) {
    return esp_ptr_in_dram(p) || esp_ptr_external_ram(p);
}
static inline bool esp_ptr_dma_capable(const void* p) {
    return esp_ptr_in_dram(p) && (uintptr_t)p < 0x1800U;
}
#endif
