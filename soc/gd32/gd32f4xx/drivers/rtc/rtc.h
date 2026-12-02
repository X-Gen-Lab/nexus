/**
 * \file            rtc.h
 * \brief           Retained GD32F470 calendar with bounded adoption and
 * rollback \author          Nexus Team
 */
#ifndef NX_GD470_RTC_H
#define NX_GD470_RTC_H
#include "nexus/io/rtc.h"

#ifdef __cplusplus
extern "C" {
#endif
/* Commissioning owns BKP0. A board that does not reserve this exact word must
 * never select this mode. A zero marker means the calendar is untrusted. */
#define NX_GD470_RTC_COMMISSIONED UINT32_C(0x4e585254)
typedef struct {
    uint64_t generation;
    uint32_t timeout_us;
    uint32_t poll_limit;
    bool open;
    bool allow_set;
    bool uncertain;
    bool gate;
    bool access;
    bool init;
    bool lock;
} nx_gd470_rtc_t;
nx_result_t nx_gd470_rtc_prepare(nx_gd470_rtc_t* state, bool allow_set,
                                 uint32_t timeout_us, uint32_t poll_limit,
                                 bool bypass, bool periodic);
nx_result_t nx_gd470_rtc_close(nx_gd470_rtc_t* state);
extern const nx_rtc_ops_t nx_gd470_rtc_ops;
#ifdef __cplusplus
}
#endif
#endif
