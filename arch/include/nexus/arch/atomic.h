/**
 * \file            atomic.h
 *
 * \brief           Inline naturally aligned 32-bit publication and RMW ports.
 *
 * \author          Nexus Team
 *
 * \note            Storage is a live, naturally aligned uint32_t; all
 *                  concurrent accesses use these helpers or compatible
 *                  compiler atomics. On IDF use internal shared data RAM
 *                  only. Exclude PSRAM, MMIO and DMA writers. Initialize
 *                  before publishing storage.
 *                  Load/store use compiler acquire/release operations on all
 *                  maintained CPUs and never mask interrupts. Other than
 *                  ARMv6-M, IDF RV32IMC and Xtensa PSRAM builds, RMW uses
 *                  compiler lock-free operations. With the IDF PSRAM
 *                  workaround, invalid word storage aborts before access.
 *                  Internal DRAM RMW uses IDF's hardware CAS dispatch.
 *                  Exclusive retries have no fixed cycle bound.
 *
 * \note            ARMv6-M and IDF RV32IMC use local IRQ exclusion for RMW.
 *                  Only privileged Thread/configurable-IRQ contexts on one
 *                  CPU may access this domain. NMI/HardFault, unprivileged
 *                  callers, another core, DMA and another security domain
 *                  must not access its storage concurrently. It is not an
 *                  SMP or bus atomic operation. No callback, allocation,
 *                  blocking call or payload copy occurs while masked.
 */
#ifndef NEXUS_ARCH_ATOMIC_H
#define NEXUS_ARCH_ATOMIC_H
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#if !(defined(__GNUC__) || defined(__clang__))
#error "Nexus inline atomics require the maintained GCC/Clang compiler port"
#endif

#ifdef __cplusplus
static_assert(sizeof(uint32_t) == 4 && sizeof(unsigned) == 4 && CHAR_BIT == 8,
              "Nexus atomics require naturally aligned 32-bit unsigned words");
#else
_Static_assert(sizeof(uint32_t) == 4 && sizeof(unsigned) == 4 && CHAR_BIT == 8,
               "Nexus atomics require naturally aligned 32-bit unsigned words");
#endif

#if defined(NX_ARCH_IDF_PSRAM)
#include "nexus/arch/atomic_storage.h"
#include <stdlib.h>
/** \brief Reject out-of-domain words before any atomic operation. */
static inline void nx_atomic_require_dram(const uint32_t* value) {
    if (!nx_arch_atomic_storage(value, sizeof(*value))) {
        abort();
    }
}
#define NX_CHECK_ATOMIC_WORD(word) nx_atomic_require_dram(word)
#else
#define NX_CHECK_ATOMIC_WORD(word) ((void)0)
#endif

#if defined(__ARM_ARCH_6M__) ||                                                \
    (defined(NX_ARCH_ESP_IDF) &&                                               \
     ((defined(__riscv) && !defined(__riscv_atomic)) ||                        \
      defined(NEXUS_ARCH_ESP_IDF_MODEL)))
#define NX_ARCH_LOCAL_IRQ_RMW 1
#include "nexus/arch/arch.h"
#elif __GCC_ATOMIC_INT_LOCK_FREE != 2 &&                                       \
    !(defined(NX_ARCH_IDF_PSRAM) && __GCC_ATOMIC_INT_LOCK_FREE == 1)
#error "Nexus RMW requires lock-free words or a reviewed local IRQ port"
#endif

/** \brief Read one word without publishing or acquiring other data. */
static inline uint32_t nx_atomic_u32_load_relaxed(const uint32_t* value) {
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_load_n(value, __ATOMIC_RELAXED);
}

/** \brief Read one word and acquire data from the observed publication. */
static inline uint32_t nx_atomic_u32_load_acquire(const uint32_t* value) {
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_load_n(value, __ATOMIC_ACQUIRE);
}

/** \brief Store one word without publishing other data. */
static inline void nx_atomic_u32_store_relaxed(uint32_t* value,
                                               uint32_t desired) {
    NX_CHECK_ATOMIC_WORD(value);
    __atomic_store_n(value, desired, __ATOMIC_RELAXED);
}

/** \brief Publish preceding data through one aligned release store. */
static inline void nx_atomic_u32_store_release(uint32_t* value,
                                               uint32_t desired) {
    NX_CHECK_ATOMIC_WORD(value);
    __atomic_store_n(value, desired, __ATOMIC_RELEASE);
}

#if defined(NX_ARCH_LOCAL_IRQ_RMW)
/**
 * \brief           Add one word under the reviewed CPU-local IRQ guard.
 * \internal        Fixed-order wrappers share this bounded implementation.
 */
static inline uint32_t nx_atomic_u32_add_guarded(uint32_t* value,
                                                 uint32_t amount) {
    nx_arch_irq_state_t previous = nx_arch_irq_save();
    uint32_t observed = nx_atomic_u32_load_acquire(value);
    nx_atomic_u32_store_release(value, (uint32_t)(observed + amount));
    nx_arch_irq_restore(previous);
    return observed;
}
#endif

/**
 * \brief           Strong acq_rel compare/exchange, acquire on failure.
 * \param[in,out]   value: Live naturally aligned word in the caller-owned
 *                  atomic domain; all concurrent accesses use this contract.
 * \param[in,out]   expected: Separate, private caller storage; failure replaces
 *                  it with the observed value. Success leaves it unchanged.
 * \param[in]       desired: Replacement word stored only when comparison
 *                  succeeds.
 * \return          True only when the original word equals expected and the
 *                  desired word was stored. No spurious failure is allowed.
 */
static inline bool nx_atomic_u32_compare_exchange_acq_rel(uint32_t* value,
                                                          uint32_t* expected,
                                                          uint32_t desired) {
#if defined(NX_ARCH_LOCAL_IRQ_RMW)
    nx_arch_irq_state_t previous = nx_arch_irq_save();
    uint32_t observed = nx_atomic_u32_load_acquire(value);
    bool matched = observed == *expected;
    if (matched) {
        nx_atomic_u32_store_release(value, desired);
    } else {
        *expected = observed;
    }
    nx_arch_irq_restore(previous);
    return matched;
#else
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_compare_exchange_n(value, expected, desired, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
#endif
}

/** \brief Add modulo 2^32 with acq_rel ordering, returning the original word.
 */
static inline uint32_t nx_atomic_u32_fetch_add_acq_rel(uint32_t* value,
                                                       uint32_t amount) {
#if defined(NX_ARCH_LOCAL_IRQ_RMW)
    return nx_atomic_u32_add_guarded(value, amount);
#else
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_fetch_add(value, amount, __ATOMIC_ACQ_REL);
#endif
}

/**
 * \brief           Add modulo 2^32 with release ordering; return original word.
 * \note            IRQ-based RMW also acquires the observed word.
 */
static inline uint32_t nx_atomic_u32_fetch_add_release(uint32_t* value,
                                                       uint32_t amount) {
#if defined(NX_ARCH_LOCAL_IRQ_RMW)
    return nx_atomic_u32_add_guarded(value, amount);
#else
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_fetch_add(value, amount, __ATOMIC_RELEASE);
#endif
}

/**
 * \brief           Subtract modulo 2^32 with acq_rel ordering; return original.
 */
static inline uint32_t nx_atomic_u32_fetch_sub_acq_rel(uint32_t* value,
                                                       uint32_t amount) {
#if defined(NX_ARCH_LOCAL_IRQ_RMW)
    return nx_atomic_u32_add_guarded(value, (uint32_t)(0u - amount));
#else
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_fetch_sub(value, amount, __ATOMIC_ACQ_REL);
#endif
}

/**
 * \brief           Subtract modulo 2^32 with release ordering; return original.
 * \note            IRQ-based RMW also acquires the observed word.
 */
static inline uint32_t nx_atomic_u32_fetch_sub_release(uint32_t* value,
                                                       uint32_t amount) {
#if defined(NX_ARCH_LOCAL_IRQ_RMW)
    return nx_atomic_u32_add_guarded(value, (uint32_t)(0u - amount));
#else
    NX_CHECK_ATOMIC_WORD(value);
    return __atomic_fetch_sub(value, amount, __ATOMIC_RELEASE);
#endif
}
#undef NX_CHECK_ATOMIC_WORD
#undef NX_ARCH_LOCAL_IRQ_RMW
#endif
