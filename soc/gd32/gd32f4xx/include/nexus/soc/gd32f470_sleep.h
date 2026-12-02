/**
 * \file            gd32f470_sleep.h
 * \brief           Baremetal shallow sleep with a live TIMER1 time domain
 * \author          Nexus Team

 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F470_SLEEP_H
#define NX_GD32F470_SLEEP_H
#include "nexus/components/clock_domain.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief Execute one shallow WFI after a closed caller-owned domain drains.
 * \note Call in privileged Thread mode with configurable interrupts unmasked.
 * Enroll every borrower in the domain and keep the wake sequence live. A
 * changed sequence returns immediately. A wake can be spurious, so retry the
 * application predicate. TIMER1 and its counter/overflow interrupt remain
 * live throughout. Arrange a separate enabled IRQ for a shorter deadline than
 * the next TIMER1 overflow. The result records WFI execution, not residency.
 */
nx_result_t nx_gd32f470_sleep(nx_clock_barrier_t barrier,
                              const uint32_t* wake_sequence, uint32_t expected,
                              bool* slept);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F470_SLEEP_H */
