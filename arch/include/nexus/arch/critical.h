/**
 * \file            critical.h
 * \brief           Hosted metadata exclusion across participating CPUs.
 * \author          Nexus Team
 */
#ifndef NEXUS_ARCH_CRITICAL_H
#define NEXUS_ARCH_CRITICAL_H
#if defined(NX_ARCH_ESP_IDF)
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \brief           Acquire the platform's shared recursive metadata lock.
 * \note            IDF tasks and kernel-callable ISRs with cache available.
 *                  Spins with local port interrupts masked. Use only for
 *                  short, bounded updates with every participant using this
 *                  lock. No blocking, yielding, callbacks, OS operations or
 *                  other locks inside. No DMA or high-priority ISR exclusion.
 */
void nx_arch_critical_enter(void);
/**
 * \brief           Release one acquisition on the entering CPU and context.
 * \note            Balance entries in reverse order. The last exit restores
 *                  the port interrupt threshold saved on entry.
 */
void nx_arch_critical_exit(void);
#ifdef __cplusplus
}
#endif
#endif
#endif
