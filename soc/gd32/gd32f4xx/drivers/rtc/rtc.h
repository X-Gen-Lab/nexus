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

/** \brief Optional polling Alarm B with no retained application request. */
typedef struct {
    nx_gd470_rtc_t base;
    bool owns_alarm;
    bool faulted;
} nx_gd470_alarm_rtc_t;

/** \brief Adopt the commissioned date without modifying an inherited alarm. */
nx_result_t nx_gd470_alarm_prepare(nx_gd470_alarm_rtc_t* state);

/** \brief Disable a comparator acquired by this owner and restore protection.
 */
nx_result_t nx_gd470_alarm_close(nx_gd470_alarm_rtc_t* state);

extern const nx_rtc_ops_t nx_gd470_alarm_rtc_ops;
/** \brief Optional explicit pulse masking within one calibration window. */
typedef struct {
    nx_gd470_rtc_t base;
    uint32_t compensation;
} nx_gd470_smooth_rtc_t;

/** \brief Read-only adoption of the commissioned calibrated calendar. */
nx_result_t nx_gd470_smooth_prepare(nx_gd470_smooth_rtc_t* state);

/** \brief Release local backup access while retaining programmed coefficients.
 */
nx_result_t nx_gd470_smooth_close(nx_gd470_smooth_rtc_t* state);

extern const nx_rtc_ops_t nx_gd470_smooth_rtc_ops;

#ifdef __cplusplus
}
#endif
#endif
