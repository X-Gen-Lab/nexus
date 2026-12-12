/**
 * \file            cmsis_vectab_virtual.h
 * \brief           Addressable host backing for the Cortex-M4 system registers
 * \author          Nexus Team
 *
 * CMSIS includes this header before defining its NVIC inlines. The hardware
 * base falls in the x86-64 ASan shadow gap. Move the modeled page only, so
 * the original CMSIS accessors and direct register reads use the same bytes.
 */
#ifndef NEXUS_TEST_GD32_SCS_H
#define NEXUS_TEST_GD32_SCS_H

#if !defined(NEXUS_CMSIS_HOST_MODEL) || !defined(SCS_BASE) || defined(__arm__)
#error "GD32 SCS relocation requires the Native CMSIS register model"
#endif

#undef SCS_BASE
#define SCS_BASE       (0x61000000UL)
#define NVIC_SetVector __NVIC_SetVector
#define NVIC_GetVector __NVIC_GetVector

#endif
