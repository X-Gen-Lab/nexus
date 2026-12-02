/**
 * \file            instance.h
 * \brief           Retained GD32F403 counter RTC and backup interface owner
 * \author          Nexus Team
 */
#ifndef NX_GD403_RTC_INSTANCE_H
#define NX_GD403_RTC_INSTANCE_H

#include "nexus/io/rtc.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Fresh zero state for the uniquely selected backup domain. */
typedef struct {
    uint8_t effects;
} nx_gd403_rtc_t;

/** \brief Adopt a powered and previously started LXTAL counter.
 * \note Privileged Thread with unmasked interrupts and a running System
 * timebase and state in primary RAM. Open may retain APB or write access until
 * close succeeds.
 */
nx_result_t nx_gd403_rtc_prepare(nx_gd403_rtc_t* state);

/** \brief Withdraw only the APB and write authority acquired by prepare. */
nx_result_t nx_gd403_rtc_close(nx_gd403_rtc_t* state);

/** \brief Factory exposes read-only 16-bit words and detach. */
extern const nx_rtc_ops_t nx_gd403_rtc_ops;

/** \brief The opt-in counter mode keeps the same immutable owner state. */
extern const nx_rtc_ops_t nx_gd403_rtc_counter_ops;

#ifdef __cplusplus
}
#endif

#endif /* NX_GD403_RTC_INSTANCE_H */
