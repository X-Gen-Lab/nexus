/**
 * \file            storage_private.h
 * \brief           Caller-owned ranges shared by the numerical control kernels
 * \author          Nexus Team
 */
#ifndef NEXUS_CONTROL_STORAGE_PRIVATE_H
#define NEXUS_CONTROL_STORAGE_PRIVATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** \brief Require a nonempty aligned span with a representable end. */
static inline bool nx_control_span(const void* pointer, size_t bytes,
                                   size_t alignment) {
    const uintptr_t address = (uintptr_t)pointer;
    return pointer != NULL && bytes != 0U && address % alignment == 0U &&
           bytes <= UINTPTR_MAX - address;
}

/** \brief Compare two previously checked spans, allowing adjacent storage. */
static inline bool nx_control_overlap(const void* a, size_t an, const void* b,
                                      size_t bn) {
    return (uintptr_t)a < (uintptr_t)b + bn && (uintptr_t)b < (uintptr_t)a + an;
}

/** \brief Reject invalid or overlapping objects before any field access. */
static inline bool nx_control_disjoint(const void* a, size_t an, const void* b,
                                       size_t bn) {
    return nx_control_span(a, an, 1U) && nx_control_span(b, bn, 1U) &&
           !nx_control_overlap(a, an, b, bn);
}

#endif /* NEXUS_CONTROL_STORAGE_PRIVATE_H */
