/**
 * \file            chip.c
 * \brief           GD32F403 and GD32F4xx factory-programmed 96-bit identity
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/chip.h"
#include "dispatch_checks.h"
#include "nexus/arch/arch.h"
#include "nexus/io/chip_silicon.h"

#ifndef NX_GD32_DBG_ADDRESS
#define NX_GD32_DBG_ADDRESS UINT32_C(0xe0042000)
#endif

#define UID_BYTES (3U * sizeof(uint32_t))

/** \brief Check output extent before reading or publishing signature words. */
static bool output_valid(const void* output, size_t size, size_t alignment) {
    return nx_io_dispatch_span(output, size, alignment) &&
           !nx_io_dispatch_overlap(
               output, size, (const void*)NX_GD32_UID_ADDRESS, UID_BYTES) &&
           !nx_io_dispatch_overlap(output, size,
                                   (const void*)NX_GD32_DENSITY_ADDRESS,
                                   sizeof(uint32_t)) &&
           !nx_io_dispatch_overlap(output, size,
                                   (const void*)NX_GD32_DBG_ADDRESS,
                                   sizeof(uint32_t));
}

nx_result_t nx_chip_uid_read(void* output, size_t capacity, size_t* bytes) {
    if (!output_valid(bytes, sizeof(*bytes), _Alignof(size_t)) ||
        (output == NULL && capacity != 0U) ||
        (output != NULL &&
         (!output_valid(output, capacity, 1U) ||
          nx_io_dispatch_overlap(output, capacity, bytes, sizeof(*bytes))))) {
        return NX_ERROR_INVALID;
    }
    if (!nx_arch_is_privileged()) {
        return NX_ERROR_CONTEXT;
    }
    if (output != NULL) {
        if (capacity < UID_BYTES) {
            return NX_ERROR_OVERFLOW;
        }
        const volatile uint32_t* uid =
            (const volatile uint32_t*)NX_GD32_UID_ADDRESS;
        uint8_t* destination = output;
        for (size_t i = 0U; i < 3U; ++i) {
            const uint32_t word = uid[i];
            for (unsigned int j = 0U; j < 4U; ++j) {
                destination[4U * i + j] = (uint8_t)(word >> (8U * j));
            }
        }
    }
    *bytes = UID_BYTES;
    return NX_SUCCESS;
}

/** \brief Both manuals define DBG_ID as a single 32-bit code without a revision
 * field. */
nx_result_t nx_chip_info_read(nx_chip_info_t* info) {
    if (!output_valid(info, sizeof(*info), _Alignof(nx_chip_info_t))) {
        return NX_ERROR_INVALID;
    }
    return nx_arch_is_privileged() ? NX_ERROR_UNSUPPORTED : NX_ERROR_CONTEXT;
}

static nx_result_t read_silicon(const void* context,
                                nx_silicon_identity_t* out) {
    if (context != NULL ||
        !output_valid(out, sizeof(*out), _Alignof(nx_silicon_identity_t)))
        return NX_ERROR_INVALID;
    if (!nx_arch_is_privileged() || nx_arch_in_isr())
        return NX_ERROR_CONTEXT;
    /* F403 RM 1.5.1 uses bits 15:0. F4xx RM 1.6.1 uses bits 31:16. */
    const uint32_t density = *(const volatile uint32_t*)NX_GD32_DENSITY_ADDRESS;
    const uint32_t kib = (density >> NX_GD32_DENSITY_SHIFT) & UINT16_MAX;
    if (kib == 0U || kib == UINT16_MAX)
        return NX_ERROR_IO;
    *out = (nx_silicon_identity_t){
        .device_id = *(const volatile uint32_t*)NX_GD32_DBG_ADDRESS,
        .flash_bytes = kib * 1024U,
        .revision_known = false,
    };
    return NX_SUCCESS;
}

const nx_silicon_source_t nx_chip_silicon_source = {.read = read_silicon};
