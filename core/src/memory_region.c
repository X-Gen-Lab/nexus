/**
 * \file            memory_region.c
 * \brief           Serialized static buffer admission and return
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */

#include "nexus/core/memory_region.h"

/** \brief Compare two validated, non-wrapping half-open spans. */
static bool overlaps(uintptr_t a, size_t a_size, uintptr_t b, size_t b_size) {
    return a < b + b_size && b < a + a_size;
}

/** \brief Check span arithmetic and keep controls out of the loan. */
static bool valid_storage(const nx_memory_region_t* region,
                          const nx_memory_lease_t* out) {
    uintptr_t control = (uintptr_t)region;
    uintptr_t output = (uintptr_t)out;
    uintptr_t first = (uintptr_t)region->base;
    size_t bytes = region->bytes;
    return region->base != NULL && bytes != 0U &&
           bytes <= UINTPTR_MAX - first &&
           sizeof(*region) <= UINTPTR_MAX - control &&
           sizeof(*out) <= UINTPTR_MAX - output &&
           !overlaps(control, sizeof(*region), output, sizeof(*out)) &&
           !overlaps(first, bytes, control, sizeof(*region)) &&
           !overlaps(first, bytes, output, sizeof(*out));
}

/** \brief Commit ownership only after all admission checks succeed. */
nx_result_t nx_memory_borrow(nx_memory_region_t* region, size_t alignment,
                             uint32_t capabilities, nx_memory_lease_t* out) {
    if (region == NULL || out == NULL || region->probe == NULL ||
        capabilities == 0U || (capabilities & ~NX_MEMORY_CAPABILITIES) != 0U ||
        alignment == 0U || (alignment & (alignment - 1U)) != 0U ||
        ((uintptr_t)region->base & (alignment - 1U)) != 0U ||
        !valid_storage(region, out)) {
        return NX_ERROR_INVALID;
    }
    if (region->borrowed) {
        return NX_ERROR_BUSY;
    }
    if (region->epoch == UINT64_MAX) {
        return NX_ERROR_EXHAUSTED;
    }
    if (!region->probe(region->base, region->bytes, capabilities)) {
        return NX_ERROR_UNSUPPORTED;
    }
    ++region->epoch;
    region->borrowed = true;
    *out = (nx_memory_lease_t){.region = region, .epoch = region->epoch};
    return NX_SUCCESS;
}

/** \brief Preserve a live lease across failed drain and stale returns. */
nx_result_t nx_memory_return(nx_memory_region_t* region,
                             nx_memory_lease_t lease, nx_result_t drain) {
    if (region == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!region->borrowed || lease.region != region ||
        lease.epoch != region->epoch) {
        return NX_ERROR_STATE;
    }
    if (drain == NX_SUCCESS) {
        region->borrowed = false;
    }
    return drain;
}
