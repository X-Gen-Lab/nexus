/**
 * \file            nx_arch_atomic_storage.c
 * \brief           IDF internal DRAM admission for shared metadata.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_memory_utils.h"
#include "nexus/arch/atomic_storage.h"

#if !defined(NEXUS_ARCH_PSRAM_MODEL) &&                                        \
    !CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND
#error "IDF must provide the Xtensa SPIRAM atomic workaround"
#endif

bool nx_arch_atomic_storage(const void* base, size_t bytes) {
    const uintptr_t start = (uintptr_t)base;
    return base != NULL && (start & 3u) == 0u && bytes != 0u &&
           bytes - 1u <= UINTPTR_MAX - start && esp_ptr_in_dram(base) &&
           esp_ptr_in_dram((const void*)(start + (bytes - 1u)));
}
