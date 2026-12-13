/**
 * \file            memory_region.h
 * \brief           Exclusive whole-buffer leases for static storage
 * \author          Nexus Team
 */
#ifndef NEXUS_CORE_MEMORY_REGION_H
#define NEXUS_CORE_MEMORY_REGION_H

#include "nexus/core/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Independent address capabilities. DMA still needs device admission.
 */
#define NX_MEMORY_INTERNAL        UINT32_C(1)
#define NX_MEMORY_BYTE            UINT32_C(2)
#define NX_MEMORY_DMA             UINT32_C(4)
#define NX_MEMORY_READ            UINT32_C(8)
#define NX_MEMORY_WRITE           UINT32_C(16)
#define NX_MEMORY_EXECUTE         UINT32_C(32)
#define NX_MEMORY_EXTERNAL        UINT32_C(64)
#define NX_MEMORY_CACHE_DEPENDENT UINT32_C(128)
#define NX_MEMORY_CACHE_OFF_SAFE  UINT32_C(256)
#define NX_MEMORY_RETAINED        UINT32_C(512)
#define NX_MEMORY_CAPABILITIES                                                 \
    (NX_MEMORY_INTERNAL | NX_MEMORY_BYTE | NX_MEMORY_DMA | NX_MEMORY_READ |    \
     NX_MEMORY_WRITE | NX_MEMORY_EXECUTE | NX_MEMORY_EXTERNAL |                \
     NX_MEMORY_CACHE_DEPENDENT | NX_MEMORY_CACHE_OFF_SAFE |                    \
     NX_MEMORY_RETAINED)

/**
 * \brief           One stable control per disjoint, live, writable object.
 * \note            Fix base, bytes and probe before use. The probe checks the
 *                  entire span without side effects, retention or reentry.
 *                  Initially zero epoch and borrowed. Serialize all operations
 *                  externally across tasks, cores and interrupt contexts.
 *                  Do not copy, reset or move the control while reachable.
 */
typedef struct {
    void* base;
    size_t bytes;
    bool (*probe)(const void* base, size_t bytes, uint32_t capabilities);
    uint64_t epoch;
    bool borrowed;
} nx_memory_region_t;

/** \brief Stable identity for a single borrow. Obsolete after return. */
typedef struct {
    const nx_memory_region_t* region;
    uint64_t epoch;
} nx_memory_lease_t;

/**
 * \brief           Lend the full span exclusively until successful return.
 * \note            Alignment is a power of two in bytes for the base address.
 *                  Require at least one known capability. Provide independent
 *                  output storage, unchanged on failure. No cache maintenance
 *                  or synchronization is implied. Retire an exhausted region.
 */
nx_result_t nx_memory_borrow(nx_memory_region_t* region, size_t alignment,
                             uint32_t capabilities, nx_memory_lease_t* out);

/**
 * \brief           Return a matching lease only after successful drain.
 * \note            The owner supplies NX_SUCCESS only after withdrawing all
 *                  users and completing hardware and cache synchronization.
 *                  On drain failure keep the lease and retry after recovery.
 */
nx_result_t nx_memory_return(nx_memory_region_t* region,
                             nx_memory_lease_t lease, nx_result_t drain);

#ifdef __cplusplus
}
#endif
#endif
