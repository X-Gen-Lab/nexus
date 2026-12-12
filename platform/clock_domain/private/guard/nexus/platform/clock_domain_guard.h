/**
 * \file            clock_domain_guard.h
 * \brief           Guarded span checks for trusted power adapters
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_CLOCK_DOMAIN_GUARD_H
#define NEXUS_CLOCK_DOMAIN_GUARD_H
#include "nexus/platform/clock_domain.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \brief           Check a span against the domain and every retained token
 * \note            Internal sleep/output admission, called with Arch guard.
 *                  Does not validate an opaque application callback context.
 */
bool nx_clock_domain_span_valid(const nx_clock_domain_t* domain,
                                const void* span, size_t bytes);
#ifdef __cplusplus
}
#endif
#endif /* NEXUS_CLOCK_DOMAIN_GUARD_H */
