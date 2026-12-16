/**
 * \file            mechanisms.h
 *
 * \brief           Private current-domain CPU register access boundary.
 *
 * \author          Nexus Team
 */
#ifndef NEXUS_ARCH_CORTEX_M_MECHANISMS_H
#define NEXUS_ARCH_CORTEX_M_MECHANISMS_H
#include "../../../private/features.h"

#ifdef NEXUS_ARCH_MECHANISM_MODEL
#include "arch_mechanism_model.h"
static inline uint32_t nx_arch_hw_mmio_read(uintptr_t address) {
    return nx_arch_model_mmio_read(address);
}
static inline void nx_arch_hw_mmio_write(uintptr_t address, uint32_t value) {
    nx_arch_model_mmio_write(address, value);
}
#else
#ifdef _MSC_VER
#define NX_ARCH_MMIO_INLINE static __forceinline
#else
#define NX_ARCH_MMIO_INLINE static inline __attribute__((always_inline))
#endif
NX_ARCH_MMIO_INLINE uint32_t nx_arch_hw_mmio_read(uintptr_t address) {
    return *(volatile const uint32_t*)address;
}
NX_ARCH_MMIO_INLINE void nx_arch_hw_mmio_write(uintptr_t address,
                                               uint32_t value) {
    *(volatile uint32_t*)address = value;
}
#undef NX_ARCH_MMIO_INLINE
#endif
#endif
