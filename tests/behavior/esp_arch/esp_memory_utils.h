/**
 * \file            esp_memory_utils.h
 * \brief           Test-only IDF internal RAM classifier.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_ARCH_MEMORY_UTILS_H
#define NEXUS_TEST_ESP_ARCH_MEMORY_UTILS_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
bool esp_ptr_in_dram(const void* address);
#ifdef __cplusplus
}
#endif
#endif
