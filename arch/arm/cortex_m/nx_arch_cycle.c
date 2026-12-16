/**
 * \file            nx_arch_cycle.c
 * \brief           Optional read-only Cortex-M cycle observations
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "private/compiler.h"

/** \brief Read reviewed, enabled DWT without changing its counter domain. */
bool nx_arch_cycle_snapshot(uint32_t* cycles) {
#if NEXUS_ARCH_HAS_DWT_CYCCNT
    if (cycles == 0 || !nx_arch_hw_is_privileged()) {
        return false;
    }
    if ((nx_arch_hw_demcr() & (1u << 24)) == 0) {
        return false;
    }
    uint32_t control = nx_arch_hw_dwt_control();
    if ((control & 1u) == 0 || (control & (1u << 25)) != 0) {
        return false;
    }
    *cycles = nx_arch_hw_cyccnt();
    return true;
#else
    (void)cycles;
    return false;
#endif
}
