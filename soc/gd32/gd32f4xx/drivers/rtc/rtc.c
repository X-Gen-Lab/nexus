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

typedef struct {
    uint32_t control;
#ifdef NX_GD470_RTC_SMOOTH
    uint32_t compensation;
    bool allow_pending;
#endif
} rtc_profile_t;

static rtc_profile_t neutral_profile(uint32_t control) {
    return (rtc_profile_t){.control = control};
}

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool source(void) {
    return nx_gd32_system_ready() && (RCU_BDCTL & SOURCE_MASK) == SOURCE;
}
static bool controls_match(uint32_t control, uint32_t pending) {
    return source() && RTC_CTL == control && RTC_PSC == PROFILE &&
           RTC_COSC == 0U && RTC_TAMP == 0U &&
           (RTC_STAT & (INIT_BITS | RTC_STAT_SOPF | pending)) == 0U;
}
static bool profile(rtc_profile_t selected) {
#ifdef NX_GD470_RTC_SMOOTH
    const uint32_t compensation = selected.compensation;
    const uint32_t pending = selected.allow_pending ? 0U : RTC_STAT_SCPF;
#else
    const uint32_t compensation = 0U;
    const uint32_t pending = RTC_STAT_SCPF;
#endif
    return controls_match(selected.control, pending) &&
           RTC_HRFC == compensation;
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
                           uint32_t poll_limit, rtc_profile_t selected) {
    if (!profile(selected))
        return NX_ERROR_STATE;
    const nx_time_us_t start = nx_time_now_us();
    const uint32_t first = RTC_SS;
    for (unsigned i = 0U; i < poll_limit && waiting(start, timeout_us); ++i) {
        if (!source())
            return NX_ERROR_STATE;
        sample_t a = sample(), b = sample();
        if (a.sub != first && a.sub == b.sub && a.time == b.time &&
            a.date == b.date) {
            if (!profile(selected))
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
static nx_result_t adopt(nx_gd470_rtc_t* s, bool allow_set, uint32_t timeout_us,
                         uint32_t poll_limit, bool bypass, bool periodic,
                         rtc_profile_t selected) {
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
    if (!profile(selected) || RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    nx_rtc_calendar_t date;
    nx_result_t status = observe(&date, timeout_us, poll_limit, selected);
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
nx_result_t nx_gd470_rtc_prepare(nx_gd470_rtc_t* s, bool allow_set,
                                 uint32_t timeout_us, uint32_t poll_limit,
                                 bool bypass, bool periodic) {
    return adopt(s, allow_set, timeout_us, poll_limit, bypass, periodic,
                 neutral_profile(RTC_CTL_BPSHAD));
}
static nx_result_t read_control(const nx_gd470_rtc_t* s, nx_rtc_snapshot_t* out,
                                rtc_profile_t selected) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!separate(s, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    if (!s->open || s->uncertain || !source() ||
        RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    nx_rtc_snapshot_t result = {.domain = {s, s->generation}};
    nx_result_t status =
        observe(&result.calendar, s->timeout_us, s->poll_limit, selected);
    if (status != NX_SUCCESS)
        return status;
    if (RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    *out = result;
    return NX_SUCCESS;
}
static nx_result_t read_calendar(const void* context, nx_rtc_snapshot_t* out) {
    return read_control(context, out, neutral_profile(RTC_CTL_BPSHAD));
}

/* Wakeup/Standby status clear bits must receive zero when only DBP changes. */
static void backup_write_access(bool enable) {
    const uint32_t clear = PMU_CTL_WURST | PMU_CTL_STBRST | PMU_CTL_BKPWEN;
    PMU_CTL = (PMU_CTL & ~clear) | (enable ? PMU_CTL_BKPWEN : 0U);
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
    backup_write_access(true);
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
        backup_write_access(false);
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
    nx_result_t result = observe(&actual, s->timeout_us, s->poll_limit,
                                 neutral_profile(RTC_CTL_BPSHAD));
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
    if (!profile(neutral_profile(RTC_CTL_BPSHAD)))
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

#ifdef NX_GD470_RTC_ALARM_B
#include "nexus/io/rtc_aux.h"

#ifndef NX_GD470_ALARM_RAM_START
extern uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
#define NX_GD470_ALARM_RAM_START ((uintptr_t)__nx_primary_region_start)
#define NX_GD470_ALARM_RAM_END   ((uintptr_t)__nx_primary_region_end)
#endif

/* RTC_STAT events and synchronization are W0C. Preserve observations from
 * other sources even if they arrive after the CPU sampled the register. */
#define ALARM_PRESERVE                                                         \
    (RTC_STAT_TP1F | RTC_STAT_TP0F | RTC_STAT_TSOVRF | RTC_STAT_TSF |          \
     RTC_STAT_WTF | RTC_STAT_ALRM0F | RTC_STAT_RSYNF)

static bool alarm_ram(const void* pointer, size_t size, size_t alignment) {
    const uintptr_t address = (uintptr_t)pointer;
    const uintptr_t end = NX_GD470_ALARM_RAM_END;
    return nx_time_span(pointer, size, alignment) &&
           address >= NX_GD470_ALARM_RAM_START && address < end &&
           size <= end - address;
}

static bool alarm_state(const nx_gd470_alarm_rtc_t* state) {
    return alarm_ram(state, sizeof(*state), _Alignof(nx_gd470_alarm_rtc_t));
}

static bool alarm_control(const nx_gd470_alarm_rtc_t* state) {
    uint32_t control = RTC_CTL;
    return (state->owns_alarm || (control & RTC_CTL_ALRM1EN) == 0U) &&
           (control & ~(uint32_t)RTC_CTL_ALRM1EN) == RTC_CTL_BPSHAD &&
           profile(neutral_profile(control)) &&
           RTC_BKP0 == NX_GD470_RTC_COMMISSIONED;
}

static nx_result_t alarm_admit(const nx_gd470_alarm_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!alarm_state(state))
        return NX_ERROR_INVALID;
    if (!state->base.open || state->faulted || !alarm_control(state))
        return NX_ERROR_STATE;
    return NX_SUCCESS;
}

nx_result_t nx_gd470_alarm_prepare(nx_gd470_alarm_rtc_t* state) {
    if (!alarm_state(state))
        return NX_ERROR_INVALID;
    if (state->owns_alarm || state->faulted)
        return NX_ERROR_BUSY;
    return nx_gd470_rtc_prepare(&state->base, false, 12000U, 8192U, false,
                                false);
}

static nx_result_t alarm_wait(nx_gd470_alarm_rtc_t* state) {
    nx_time_us_t start = nx_time_now_us();
    for (uint32_t poll = 0U; poll < state->base.poll_limit &&
                             waiting(start, state->base.timeout_us);
         ++poll) {
        if (!alarm_control(state))
            return NX_ERROR_IO;
        if ((RTC_STAT & RTC_STAT_ALRM1WF) != 0U)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t alarm_change(nx_gd470_alarm_rtc_t* state, bool enabled,
                                uint32_t match) {
    nx_result_t result = begin(&state->base);
    if (result == NX_SUCCESS && !alarm_control(state))
        result = NX_ERROR_IO;
    if (result == NX_SUCCESS) {
        state->owns_alarm = true;
        RTC_CTL &= ~(uint32_t)RTC_CTL_ALRM1EN;
        nx_arch_dsb();
        result =
            (RTC_CTL & RTC_CTL_ALRM1EN) == 0U ? alarm_wait(state) : NX_ERROR_IO;
    }

    if (result == NX_SUCCESS) {
        state->owns_alarm = false;
        if (enabled) {
            if ((RTC_STAT & RTC_STAT_ALRM1F) != 0U) {
                result = NX_ERROR_BUSY;
            } else {
                /* RM §17.3.6 and §17.4.19: match date and time, mask SSR.
                 * SPL helpers relock separately. One checked ownership window
                 * is needed across both registers and the enable readback. */
                RTC_ALRM1TD = match;
                RTC_ALRM1SS = 0U;
                nx_arch_dsb();
                if (RTC_ALRM1TD != match || RTC_ALRM1SS != 0U) {
                    result = NX_ERROR_IO;
                } else {
                    state->owns_alarm = true;
                    RTC_CTL |= RTC_CTL_ALRM1EN;
                    nx_arch_dsb();
                    if ((RTC_CTL & RTC_CTL_ALRM1EN) == 0U)
                        result = NX_ERROR_IO;
                }
            }
        }
    }

    const nx_result_t closed = cleanup(&state->base);
    if (closed != NX_SUCCESS)
        result = closed;
    state->faulted = result != NX_SUCCESS && result != NX_ERROR_BUSY;
    return result;
}

static nx_result_t alarm_b(void* context, bool enabled,
                           const nx_rtc_alarm_t* alarm) {
    nx_gd470_alarm_rtc_t* state = context;
    const nx_result_t valid = alarm_admit(state);
    if (valid != NX_SUCCESS)
        return valid;
    if (!separate(&state->base, alarm, sizeof(*alarm)) ||
        nx_time_overlap(alarm, sizeof(*alarm), state, sizeof(*state)) ||
        nx_rtc_alarm_validate(alarm) != NX_SUCCESS)
        return NX_ERROR_INVALID;
    if (!enabled && !state->owns_alarm)
        return NX_SUCCESS;
    if (enabled && (RTC_STAT & RTC_STAT_ALRM1F) != 0U)
        return NX_ERROR_BUSY;
    const uint32_t match = (bcd(alarm->day) << 24U) |
                           (bcd(alarm->hour) << 16U) |
                           (bcd(alarm->minute) << 8U) | bcd(alarm->second);
    return alarm_change(state, enabled, match);
}

static nx_result_t alarm_events(void* context, uint32_t* out) {
    nx_gd470_alarm_rtc_t* state = context;
    const nx_result_t valid = alarm_admit(state);
    if (valid != NX_SUCCESS)
        return valid;
    if (!alarm_ram(out, sizeof(*out), _Alignof(uint32_t)) ||
        nx_time_overlap(out, sizeof(*out), state, sizeof(*state)))
        return NX_ERROR_INVALID;
    *out = (RTC_STAT & RTC_STAT_ALRM1F) != 0U ? NX_RTC_EVENT_ALARM_B : 0U;
    return NX_SUCCESS;
}

static nx_result_t alarm_acknowledge(void* context, uint32_t selected) {
    nx_gd470_alarm_rtc_t* state = context;
    const nx_result_t valid = alarm_admit(state);
    if (valid != NX_SUCCESS)
        return valid;
    if ((selected & ~(uint32_t)NX_RTC_EVENT_ALARM_B) != 0U)
        return NX_ERROR_INVALID;
    if (selected == 0U || (RTC_STAT & RTC_STAT_ALRM1F) == 0U)
        return NX_SUCCESS;
    nx_result_t result = begin(&state->base);
    if (result == NX_SUCCESS && !alarm_control(state))
        result = NX_ERROR_IO;
    if (result == NX_SUCCESS) {
        RTC_STAT = ALARM_PRESERVE;
        nx_arch_dsb();
        result =
            (RTC_STAT & RTC_STAT_ALRM1F) == 0U ? NX_SUCCESS : NX_ERROR_BUSY;
    }
    const nx_result_t closed = cleanup(&state->base);
    if (closed != NX_SUCCESS) {
        state->faulted = true;
        return closed;
    }
    return result;
}

static nx_result_t alarm_read(const void* context, nx_rtc_snapshot_t* out) {
    const nx_gd470_alarm_rtc_t* state = context;
    const nx_result_t valid = alarm_admit(state);
    if (valid != NX_SUCCESS)
        return valid;
    if (!alarm_ram(out, sizeof(*out), _Alignof(nx_rtc_snapshot_t)) ||
        nx_time_overlap(out, sizeof(*out), state, sizeof(*state)))
        return NX_ERROR_INVALID;
    return read_control(&state->base, out, neutral_profile(RTC_CTL));
}

nx_result_t nx_gd470_alarm_close(nx_gd470_alarm_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!alarm_state(state))
        return NX_ERROR_INVALID;
    state->base.open = false;
    nx_result_t result = cleanup(&state->base);
    if (result == NX_SUCCESS && state->owns_alarm) {
        result =
            alarm_control(state) ? alarm_change(state, false, 0U) : NX_ERROR_IO;
    }
    if (result == NX_SUCCESS)
        state->faulted = false;
    return result;
}

static nx_result_t stop_alarm(void* context) {
    return nx_gd470_alarm_close(context);
}

static const nx_rtc_aux_ops_t alarm_ops = {.alarm_b = alarm_b,
                                           .events = alarm_events,
                                           .acknowledge = alarm_acknowledge};
const nx_rtc_ops_t nx_gd470_alarm_rtc_ops = {
    .read = alarm_read, .stop = stop_alarm, .auxiliary = &alarm_ops};
#endif

#ifdef NX_GD470_RTC_SMOOTH
#include "nexus/io/rtc_aux.h"

#define SMOOTH_MASK (RTC_HRFC_CMSK | RTC_HRFC_CWND8 | RTC_HRFC_CWND16)

#ifndef NX_GD470_SMOOTH_RAM_START
extern const uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
extern const uint8_t __nx_flash_start[], __nx_flash_image_load_end[];
#define NX_GD470_SMOOTH_RAM_START   ((uintptr_t)__nx_primary_region_start)
#define NX_GD470_SMOOTH_RAM_END     ((uintptr_t)__nx_primary_region_end)
#define NX_GD470_SMOOTH_FLASH_START ((uintptr_t)__nx_flash_start)
#define NX_GD470_SMOOTH_FLASH_END   ((uintptr_t)__nx_flash_image_load_end)
#endif
#ifndef NX_GD470_SMOOTH_WRITE
#define NX_GD470_SMOOTH_WRITE(compensation) (RTC_HRFC = (compensation))
#endif

static bool smooth_storage(const void* pointer, size_t size, size_t alignment,
                           bool writable) {
    if (!nx_time_span(pointer, size, alignment))
        return false;
    const uintptr_t first = (uintptr_t)pointer;
    const uintptr_t last = first + size;
    return (first >= NX_GD470_SMOOTH_RAM_START &&
            last <= NX_GD470_SMOOTH_RAM_END) ||
           (!writable && first >= NX_GD470_SMOOTH_FLASH_START &&
            last <= NX_GD470_SMOOTH_FLASH_END);
}

static bool smooth_state(const nx_gd470_smooth_rtc_t* state) {
    return smooth_storage(state, sizeof(*state),
                          _Alignof(nx_gd470_smooth_rtc_t), true);
}

static rtc_profile_t smooth_profile(uint32_t compensation) {
    return (rtc_profile_t){.control = RTC_CTL_BPSHAD,
                           .compensation = compensation,
                           .allow_pending = true};
}

static bool smooth_valid(uint32_t compensation) {
    const uint32_t windows = compensation & (RTC_HRFC_CWND8 | RTC_HRFC_CWND16);
    return !(compensation & ~(uint32_t)SMOOTH_MASK) &&
           windows != (RTC_HRFC_CWND8 | RTC_HRFC_CWND16) &&
           (!(windows & RTC_HRFC_CWND8) || !(compensation & 3U)) &&
           (!(windows & RTC_HRFC_CWND16) || !(compensation & 1U));
}

nx_result_t nx_gd470_smooth_prepare(nx_gd470_smooth_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!smooth_state(state))
        return NX_ERROR_INVALID;
    if (!source())
        return NX_ERROR_STATE;
    const uint32_t compensation = RTC_HRFC;
    if (!smooth_valid(compensation))
        return NX_ERROR_STATE;
    const nx_result_t result = adopt(&state->base, false, 12000U, 8192U, false,
                                     false, smooth_profile(compensation));
    if (result == NX_SUCCESS)
        state->compensation = compensation;
    return result;
}

static nx_result_t smooth_admit(const nx_gd470_smooth_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!smooth_state(state))
        return NX_ERROR_INVALID;
    if (!state->base.open || state->base.uncertain ||
        !profile(smooth_profile(state->compensation)) ||
        RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
        return NX_ERROR_STATE;
    return NX_SUCCESS;
}

/** \brief SCPF confirms acceptance even when programming the same value. */
static nx_result_t commit_compensation(nx_gd470_smooth_rtc_t* state,
                                       uint32_t compensation,
                                       nx_time_us_t start) {
    NX_GD470_SMOOTH_WRITE(compensation);
    nx_arch_dsb();
    for (uint32_t i = 0U;
         i < state->base.poll_limit && waiting(start, state->base.timeout_us);
         ++i) {
        if (!controls_match(RTC_CTL_BPSHAD, 0U) ||
            RTC_BKP0 != NX_GD470_RTC_COMMISSIONED)
            return NX_ERROR_IO;
        const uint32_t observed = RTC_HRFC;
        if (observed != state->compensation && observed != compensation)
            return NX_ERROR_IO;
        if (observed == compensation && (RTC_STAT & RTC_STAT_SCPF)) {
            state->compensation = compensation;
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t calibrate(void* context, const nx_rtc_calibration_t* input) {
    nx_gd470_smooth_rtc_t* state = context;
    nx_result_t result = smooth_admit(state);
    if (result != NX_SUCCESS)
        return result;
    if (!smooth_storage(input, sizeof(*input), _Alignof(nx_rtc_calibration_t),
                        false) ||
        nx_time_overlap(input, sizeof(*input), state, sizeof(*state)))
        return NX_ERROR_INVALID;

    const nx_rtc_calibration_t settings = *input;
    if (settings.kind == NX_RTC_CALIBRATION_COARSE || settings.add512)
        return NX_ERROR_UNSUPPORTED;
    if (settings.kind != NX_RTC_CALIBRATION_SMOOTH || settings.subtract ||
        settings.pulses > 511U ||
        (settings.window_seconds != 8U && settings.window_seconds != 16U &&
         settings.window_seconds != 32U))
        return NX_ERROR_INVALID;
    const uint32_t compensation =
        settings.pulses |
        (settings.window_seconds == 8U ? RTC_HRFC_CWND8 : 0U) |
        (settings.window_seconds == 16U ? RTC_HRFC_CWND16 : 0U);
    if (!smooth_valid(compensation))
        return NX_ERROR_INVALID;
    if (RTC_STAT & RTC_STAT_SCPF)
        return NX_ERROR_BUSY;
    const nx_time_us_t start = nx_time_now_us();
    if (start == NX_DEADLINE_NEVER)
        return NX_ERROR_STATE;

    result = begin(&state->base);
    if (result == NX_SUCCESS)
        result = smooth_admit(state);
    if (result == NX_SUCCESS &&
        (!(RCU_APB1EN & RCU_APB1EN_PMUEN) || !(PMU_CTL & PMU_CTL_BKPWEN)))
        result = NX_ERROR_IO;
    if (result == NX_SUCCESS) {
        const nx_time_us_t now = nx_time_now_us();
        if (now == NX_DEADLINE_NEVER || now < start)
            result = NX_ERROR_STATE;
        else if (now - start >= state->base.timeout_us)
            result = NX_ERROR_TIMEOUT;
    }
    if (result == NX_SUCCESS && (RTC_STAT & RTC_STAT_SCPF))
        result = NX_ERROR_BUSY;
    if (result == NX_SUCCESS) {
        result = commit_compensation(state, compensation, start);
        state->base.uncertain = result != NX_SUCCESS;
    }
    const nx_result_t closed = cleanup(&state->base);
    if (closed != NX_SUCCESS) {
        state->base.uncertain = true;
        return closed;
    }
    return result;
}

static nx_result_t smooth_read(const void* context, nx_rtc_snapshot_t* out) {
    const nx_gd470_smooth_rtc_t* state = context;
    const nx_result_t result = smooth_admit(state);
    if (result != NX_SUCCESS)
        return result;
    if (!smooth_storage(out, sizeof(*out), _Alignof(nx_rtc_snapshot_t), true) ||
        nx_time_overlap(out, sizeof(*out), state, sizeof(*state)))
        return NX_ERROR_INVALID;
    return read_control(&state->base, out, smooth_profile(state->compensation));
}

nx_result_t nx_gd470_smooth_close(nx_gd470_smooth_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!smooth_state(state))
        return NX_ERROR_INVALID;
    return nx_gd470_rtc_close(&state->base);
}

static nx_result_t stop_smooth(void* context) {
    return nx_gd470_smooth_close(context);
}

static const nx_rtc_aux_ops_t smooth_ops = {.calibrate = calibrate};
const nx_rtc_ops_t nx_gd470_smooth_rtc_ops = {
    .read = smooth_read, .stop = stop_smooth, .auxiliary = &smooth_ops};
#endif
