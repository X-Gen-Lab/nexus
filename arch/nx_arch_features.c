/**
 * \file            nx_arch_features.c
 * \brief           Immutable CPU facts independent of optional mechanisms
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-14
 *
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "private/features.h"

nx_arch_features_t nx_arch_features(void) {
    const nx_arch_features_t features = {
        NEXUS_ARCH_DCACHE_LINE_BYTES,
        NEXUS_ARCH_ICACHE_LINE_BYTES,
        NEXUS_ARCH_MPU_VERSION,
        NEXUS_ARCH_HAS_DWT_CYCCNT != 0,
        NEXUS_ARCH_HAS_SAU != 0,
        (nx_arch_security_state_t)NEXUS_ARCH_SECURITY_STATE};
    return features;
}
