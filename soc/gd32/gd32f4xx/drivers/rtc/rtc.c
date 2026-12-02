/**
 * \file            rtc.c
 * \brief           GD32F470 retained RTC calendar owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "rtc.h"
#include "gd32f4xx_pmu.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_rtc.h"
#include "nexus/arch/arch.h"
#include "rtc_lptim_internal.h"

#define PROFILE (PSC_FACTOR_A(127U) | PSC_FACTOR_S(255U))
#define SOURCE                                                                 \
    (RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB | RCU_RTCSRC_LXTAL |               \
     RCU_BDCTL_RTCEN)
#define SOURCE_MASK                                                            \
    (RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB | RCU_BDCTL_LXTALBPS |             \
     RCU_BDCTL_RTCSRC | RCU_BDCTL_RTCEN | RCU_BDCTL_BKPRST)
#define INIT_BITS (RTC_STAT_INITM | RTC_STAT_INITF)
typedef struct {
    uint32_t sub, time, date;
} sample_t;

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool source(void) {
    return nx_gd32_system_ready() && (RCU_BDCTL & SOURCE_MASK) == SOURCE;
}
static bool profile(void) {
    return source() && RTC_CTL == RTC_CTL_BPSHAD && RTC_PSC == PROFILE &&
           RTC_COSC == 0U && RTC_HRFC == 0U && RTC_TAMP == 0U &&
           (RTC_STAT & (RTC_STAT_SOPF | RTC_STAT_SCPF)) == 0U;
}
static bool waiting(nx_time_us_t started, uint32_t timeout_us) {
    nx_time_us_t now = nx_time_now_us();
    return now != UINT64_MAX && now >= started && now - started < timeout_us;
}
static sample_t sample(void) {
    sample_t s;
    s.sub = RTC_SS;
    s.time = RTC_TIME;
    s.date = RTC_DATE;
    return s;
}
static bool digit(uint32_t bcd, uint8_t* out) {
    if ((bcd >> 4U) > 9U || (bcd & 15U) > 9U)
        return false;
    *out = (uint8_t)((bcd >> 4U) * 10U + (bcd & 15U));
    return true;
}
static bool decode(const sample_t* s, nx_rtc_calendar_t* v) {
    v->weekday = (uint8_t)GET_DATE_DOW(s->date);
    return s->sub <= 255U && (s->time & RTC_TIME_PM) == 0U &&
           digit(GET_DATE_YR(s->date), &v->year) &&
           digit(GET_DATE_MON(s->date), &v->month) &&
           digit(GET_DATE_DAY(s->date), &v->day) &&
           digit(GET_TIME_HR(s->time), &v->hour) &&
           digit(GET_TIME_MN(s->time), &v->minute) &&
           digit(GET_TIME_SC(s->time), &v->second) &&
           nx_rtc_calendar_validate(v) == NX_SUCCESS;
}
/* Erratum 2.2.1 allows a stale ready flag. Observe actual divider movement,
 * then use RM 17.3.7's two identical SS/TIME/DATE samples in bypass mode. */
static nx_result_t observe(nx_rtc_calendar_t* v, uint32_t timeout_us,
                           uint32_t poll_limit) {
    if (!profile() || (RTC_STAT & INIT_BITS) != 0U)
        return NX_ERROR_STATE;
    const nx_time_us_t start = nx_time_now_us();
    const uint32_t first = RTC_SS;
    for (unsigned i = 0U; i < poll_limit && waiting(start, timeout_us); ++i) {
        if (!source())
            return NX_ERROR_STATE;
        sample_t a = sample(), b = sample();
        if (a.sub != first && a.sub == b.sub && a.time == b.time &&
            a.date == b.date) {
            if (!profile() || (RTC_STAT & INIT_BITS) != 0U)
                return NX_ERROR_STATE;
            return decode(&a, v) ? NX_SUCCESS : NX_ERROR_IO;
        }
    }
    return NX_ERROR_TIMEOUT;
}
static bool separate(const nx_gd470_rtc_t* s, const void* a, size_t n) {
    return !nx_time_overlap(s, sizeof(*s), a, n) &&
           !nx_time_overlap((const void*)(uintptr_t)RTC_BASE, 0xa0U, a, n) &&
           !nx_time_overlap((const void*)(uintptr_t)PMU_BASE, 8U, a, n) &&
           !nx_time_overlap((const void*)(uintptr_t)RCU_BASE, 0x100U, a, n);
}
nx_result_t nx_gd470_rtc_prepare(nx_gd470_rtc_t* s, bool allow_set,
                                 uint32_t timeout_us, uint32_t poll_limit,
                                 bool bypass, bool periodic) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!timeout_us || !poll_limit || bypass || periodic)
        return NX_ERROR_INVALID;
    if (s->open || s->gate || s->access || s->init || s->lock)
        return NX_ERROR_BUSY;
    if (s->generation == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    if (!profile() || RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    nx_rtc_calendar_t date;
    nx_result_t status = observe(&date, timeout_us, poll_limit);
    if (status != NX_SUCCESS)
        return status;
    if (RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    ++s->generation;
    s->allow_set = allow_set;
    s->timeout_us = timeout_us;
    s->poll_limit = poll_limit;
    s->uncertain = false;
    s->open = true;
    return NX_SUCCESS;
}
static nx_result_t read_calendar(const void* ctx, nx_rtc_snapshot_t* out) {
    const nx_gd470_rtc_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!separate(s, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    if (!s->open || s->uncertain || !source() ||
        RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    nx_rtc_snapshot_t result = {.domain = {s, s->generation}};
    nx_result_t status =
        observe(&result.calendar, s->timeout_us, s->poll_limit);
    if (status != NX_SUCCESS)
        return status;
    if (RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    *out = result;
    return NX_SUCCESS;
}
static nx_result_t begin(nx_gd470_rtc_t* s) {
    if ((RCU_APB1EN & RCU_APB1EN_PMUEN) == 0U) {
        s->gate = true;
        rcu_periph_clock_enable(RCU_PMU);
        nx_arch_dsb();
        if ((RCU_APB1EN & RCU_APB1EN_PMUEN) == 0U)
            return NX_ERROR_IO;
    }
    if ((PMU_CTL & PMU_CTL_BKPWEN) != 0U)
        return NX_ERROR_BUSY;
    s->access = true;
    pmu_backup_write_enable();
    nx_arch_dsb();
    if ((PMU_CTL & PMU_CTL_BKPWEN) == 0U)
        return NX_ERROR_IO;
    s->lock = true;
    RTC_WPK = RTC_UNLOCK_KEY1;
    RTC_WPK = RTC_UNLOCK_KEY2;
    return NX_SUCCESS;
}
/* Withdrawal closes backup writes even if the RTC clock fails while INITM is
 * pending. The retained init receipt can be retried after the source returns.
 */
static nx_result_t cleanup(nx_gd470_rtc_t* s) {
    if ((s->init || s->lock) && source()) {
        if (!s->access)
            (void)begin(s);
        if (s->init && s->access && (RCU_APB1EN & RCU_APB1EN_PMUEN) != 0U &&
            (PMU_CTL & PMU_CTL_BKPWEN) != 0U) {
            RTC_WPK = RTC_UNLOCK_KEY1;
            RTC_WPK = RTC_UNLOCK_KEY2;
            rtc_init_mode_exit();
            nx_arch_dsb();
            if ((RTC_STAT & INIT_BITS) == 0U)
                s->init = false;
        }
    }
    if (s->access) {
        if ((RCU_APB1EN & RCU_APB1EN_PMUEN) == 0U)
            return NX_ERROR_IO;
        if (s->lock && source()) {
            RTC_WPK = RTC_LOCK_KEY;
            nx_arch_dsb();
            s->lock = false;
        }
        pmu_backup_write_disable();
        nx_arch_dsb();
        if ((PMU_CTL & PMU_CTL_BKPWEN) != 0U)
            return NX_ERROR_IO;
        s->access = false;
    }
    if (s->gate) {
        rcu_periph_clock_disable(RCU_PMU);
        nx_arch_dsb();
        if ((RCU_APB1EN & RCU_APB1EN_PMUEN) != 0U)
            return NX_ERROR_IO;
        s->gate = false;
    }
    return (s->init || s->lock) ? NX_ERROR_IO : NX_SUCCESS;
}
static uint32_t bcd(uint8_t n) {
    return ((uint32_t)n / 10U << 4U) | (n % 10U);
}
static bool same(const nx_rtc_calendar_t* a, const nx_rtc_calendar_t* b) {
    return a->year == b->year && a->month == b->month && a->day == b->day &&
           a->weekday == b->weekday && a->hour == b->hour &&
           a->minute == b->minute && a->second == b->second;
}
static nx_result_t update(nx_gd470_rtc_t* s, const nx_rtc_calendar_t* c) {
    /* Publish invalidity first, including to a later boot, before touching
     * either half of the retained calendar. Only successful readback commits.
     */
    RTC_BKP0 = 0U;
    nx_arch_dsb();
    if (RTC_BKP0 != 0U)
        return NX_ERROR_IO;
    s->uncertain = true;
    s->init = true;
    RTC_STAT |= RTC_STAT_INITM;
    const nx_time_us_t start = nx_time_now_us();
    unsigned i = 0;
    while ((RTC_STAT & RTC_STAT_INITF) == 0U) {
        if (!source())
            return NX_ERROR_STATE;
        if (++i == s->poll_limit || !waiting(start, s->timeout_us))
            return NX_ERROR_TIMEOUT;
    }
    RTC_TIME = TIME_HR(bcd(c->hour)) | TIME_MN(bcd(c->minute)) |
               TIME_SC(bcd(c->second));
    RTC_DATE = DATE_YR(bcd(c->year)) | DATE_MON(bcd(c->month)) |
               DATE_DAY(bcd(c->day)) | DATE_DOW(c->weekday);
    rtc_init_mode_exit();
    nx_arch_dsb();
    if ((RTC_STAT & INIT_BITS) != 0U)
        return NX_ERROR_IO;
    s->init = false;
    nx_rtc_calendar_t actual;
    nx_result_t result = observe(&actual, s->timeout_us, s->poll_limit);
    if (result != NX_SUCCESS)
        return result;
    if (!same(c, &actual))
        return NX_ERROR_IO;
    RTC_BKP0 = NX_GD470_RTC_COMMISSIONED;
    nx_arch_dsb();
    return RTC_BKP0 == NX_GD470_RTC_COMMISSIONED ? NX_SUCCESS : NX_ERROR_IO;
}
static nx_result_t set_calendar(void* ctx, const nx_rtc_calendar_t* c) {
    nx_gd470_rtc_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!separate(s, c, sizeof(*c)) ||
        nx_rtc_calendar_validate(c) != NX_SUCCESS)
        return NX_ERROR_INVALID;
    if (!s->open)
        return NX_ERROR_STATE;
    if (!s->allow_set)
        return NX_ERROR_UNSUPPORTED;
    if (s->generation == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    nx_result_t status = cleanup(s);
    if (status != NX_SUCCESS)
        return status;
    if (!profile() || (RTC_STAT & INIT_BITS) != 0U)
        return NX_ERROR_STATE;
    const uint32_t marker = RTC_BKP0;
    if (marker != NX_GD470_RTC_COMMISSIONED && !(s->uncertain && marker == 0U))
        return NX_ERROR_STATE;
    status = begin(s);
    if (status == NX_SUCCESS)
        status = update(s, c);
    nx_result_t restored = cleanup(s);
    if (restored != NX_SUCCESS) {
        s->uncertain = true;
        return restored;
    }
    if (status == NX_SUCCESS) {
        ++s->generation;
        s->uncertain = false;
    }
    return status;
}
nx_result_t nx_gd470_rtc_close(nx_gd470_rtc_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    s->open = false;
    return cleanup(s);
}
static nx_result_t stop(void* ctx) {
    return nx_gd470_rtc_close(ctx);
}
const nx_rtc_ops_t nx_gd470_rtc_ops = {
    .read = read_calendar, .set = set_calendar, .stop = stop};
