/**
 * \file            checked_overlap.h
 * \brief           Private byte-range checks for I/O mechanisms
 * \author          Nexus Team
 */
#ifndef NEXUS_IO_CHECKED_OVERLAP_H
#define NEXUS_IO_CHECKED_OVERLAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** \brief Treat a wrapped exclusive end as a conflict before comparing spans.
 */
static inline bool overlaps(const void* first, size_t first_bytes,
                            const void* second, size_t second_bytes) {
    uintptr_t a = (uintptr_t)first;
    uintptr_t b = (uintptr_t)second;
    return first_bytes > UINTPTR_MAX - a || second_bytes > UINTPTR_MAX - b ||
           (a < b + second_bytes && b < a + first_bytes);
}

#endif
