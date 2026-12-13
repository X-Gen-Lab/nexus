/**
 * \file            atomic_storage.h
 * \brief           Internal DRAM admission for IDF Xtensa PSRAM builds.
 * \author          Nexus Team
 */
#ifndef NEXUS_ARCH_ATOMIC_STORAGE_H
#define NEXUS_ARCH_ATOMIC_STORAGE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if defined(NX_ARCH_IDF_PSRAM)
#if !defined(NX_ARCH_ESP_IDF)
#error "Atomic storage admission requires the hosted PSRAM profile"
#endif
#if !defined(NEXUS_ARCH_PSRAM_MODEL) &&                                        \
    (!defined(__XTENSA__) || !__XCHAL_HAVE_S32C1I)
#error "IDF PSRAM word atomics require the reviewed Xtensa CAS port"
#endif
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \brief           Admit a live word-aligned object for atomic metadata.
 * \param[in]       base: Start address, never dereferenced.
 * \param[in]       bytes: Nonzero complete object size.
 * \return          True only for a span contained in internal DRAM.
 * \note            Task or kernel-callable ISR with cache available.
 *                  Callers own lifetime and exclusive initialization.
 */
bool nx_arch_atomic_storage(const void* base, size_t bytes);
#ifdef __cplusplus
}
#endif
#endif
#endif
