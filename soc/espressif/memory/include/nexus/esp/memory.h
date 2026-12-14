/**
 * \file            memory.h
 * \brief           ESP-IDF memory class admission
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_MEMORY_H
#define NEXUS_ESP_MEMORY_H

#include "nexus/core/memory_region.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief           Probe one caller-proven live, contiguous object before use.
 * \note            Default data belongs to internal DRAM. Explicit EXTERNAL
 *                  allows S3 data PSRAM only with cache enabled and no XIP
 *                  relocation. External DMA is never assumed. EXECUTE checks
 *                  internal instruction addresses, not MPU permissions.
 *                  RETAINED identifies RTC slow storage only. The owner must
 *                  separately arrange power retention and validate contents.
 *                  CACHE_OFF_SAFE describes storage, never the probe itself.
 *                  Run this check with caches available. The caller guarantees
 *                  object permissions, lifetime and transfer constraints.
 */
bool nx_esp_memory_supports(const void* base, size_t bytes,
                            uint32_t capabilities);

#ifdef __cplusplus
}
#endif
#endif
