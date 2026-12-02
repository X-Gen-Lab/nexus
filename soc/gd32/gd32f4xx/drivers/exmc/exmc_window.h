/**
 * \file            exmc_window.h
 * \brief           Shared exclusive CPU window lease mechanics
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_EXMC_WINDOW_H
#define NX_GD_EXMC_WINDOW_H
#include "dispatch_checks.h"
#include "nexus/arch/arch.h"
#include "nexus/io/memory_window.h"

static bool exmc_storage(const void* p, size_t bytes, size_t alignment,
                         const void* owner, size_t owner_size,
                         const void* config, size_t config_size,
                         const void* pins, size_t pins_size) {
    return nx_io_dispatch_span(p, bytes, alignment) &&
           !nx_io_dispatch_overlap(p, bytes,
                                   (const void*)(uintptr_t)UINT32_C(0x40000000),
                                   UINT32_C(0xbfffffff)) &&
           !nx_io_dispatch_overlap(p, bytes, owner, owner_size) &&
           (!config ||
            (!nx_io_dispatch_overlap(p, bytes, config, config_size) &&
             !nx_io_dispatch_overlap(p, bytes, pins, pins_size)));
}
static nx_result_t exmc_borrow(void* owner, nx_memory_window_lease_t** active,
                               uint64_t* generation, uintptr_t address,
                               size_t bytes, nx_memory_window_lease_t* loan) {
    if (*active)
        return NX_ERROR_BUSY;
    if (loan->owner || loan->address || loan->bytes || loan->epoch)
        return NX_ERROR_INVALID;
    *loan = (nx_memory_window_lease_t){owner, address, bytes, ++*generation};
    *active = loan;
    return NX_SUCCESS;
}
static inline nx_result_t
exmc_return_checked(void* owner, nx_memory_window_lease_t** active, bool live,
                    uint64_t generation, uintptr_t address, size_t bytes,
                    nx_memory_window_lease_t* loan, uint64_t epoch,
                    bool (*fenced)(void)) {
    if (!loan || *active != loan)
        return NX_ERROR_INVALID;
    if (!live || loan->owner != owner || epoch != generation ||
        loan->epoch != epoch || loan->address != address ||
        loan->bytes != bytes)
        return NX_ERROR_STATE;
    nx_arch_dsb();
    if (fenced && !fenced())
        return NX_ERROR_STATE;
    *loan = (nx_memory_window_lease_t){0};
    *active = NULL;
    return NX_SUCCESS;
}
static inline nx_result_t
exmc_return(void* owner, nx_memory_window_lease_t** active, bool live,
            uint64_t generation, uintptr_t address, size_t bytes,
            nx_memory_window_lease_t* loan, uint64_t epoch) {
    return exmc_return_checked(owner, active, live, generation, address, bytes,
                               loan, epoch, NULL);
}
#endif
