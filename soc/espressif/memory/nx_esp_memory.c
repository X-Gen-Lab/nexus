/**
 * \file            nx_esp_memory.c
 * \brief           ESP-IDF address checks for explicit memory classes
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */

#include "esp_memory_utils.h"
#include "nexus/esp/memory.h"

/** \brief Probe only one requested class. There is no fallback to PSRAM. */
static bool supports_address(const void* p, uint32_t caps) {
    if ((caps & NX_MEMORY_EXTERNAL) != 0U) {
#if CONFIG_IDF_TARGET_ESP32S3 && CONFIG_SPIRAM && !CONFIG_SPIRAM_RODATA &&     \
    !CONFIG_SPIRAM_FETCH_INSTRUCTIONS
        return (caps & (NX_MEMORY_INTERNAL | NX_MEMORY_DMA | NX_MEMORY_EXECUTE |
                        NX_MEMORY_CACHE_OFF_SAFE | NX_MEMORY_RETAINED)) == 0U &&
               esp_ptr_external_ram(p) && esp_ptr_byte_accessible(p);
#else
        return false;
#endif
    }
    if ((caps & NX_MEMORY_CACHE_DEPENDENT) != 0U) {
        return false;
    }
    /* On C3, the internal data predicate excludes instruction addresses. */
    if ((caps & NX_MEMORY_EXECUTE) != 0U) {
        return (caps & (NX_MEMORY_WRITE | NX_MEMORY_READ | NX_MEMORY_BYTE |
                        NX_MEMORY_DMA | NX_MEMORY_RETAINED)) == 0U &&
               esp_ptr_in_iram(p) && esp_ptr_executable(p);
    }
    if (!esp_ptr_internal(p)) {
        return false;
    }
    if ((caps & NX_MEMORY_RETAINED) != 0U) {
        return (caps & (NX_MEMORY_DMA | NX_MEMORY_BYTE)) == 0U &&
               esp_ptr_in_rtc_slow(p);
    }
    return esp_ptr_in_dram(p) &&
           ((caps & NX_MEMORY_BYTE) == 0U || esp_ptr_byte_accessible(p)) &&
           ((caps & NX_MEMORY_DMA) == 0U || esp_ptr_dma_capable(p));
}

/** \brief Probe both inclusive endpoints of one live object. */
bool nx_esp_memory_supports(const void* base, size_t bytes,
                            uint32_t capabilities) {
    uintptr_t first = (uintptr_t)base;
    if (base == NULL || bytes == 0U || bytes > UINTPTR_MAX - first ||
        capabilities == 0U || (capabilities & ~NX_MEMORY_CAPABILITIES) != 0U) {
        return false;
    }
    return supports_address(base, capabilities) &&
           supports_address((const void*)(first + bytes - 1U), capabilities);
}
