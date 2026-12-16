/**
 * \file            counter.c
 * \brief           Adopt the F403 backup domain through its counter RTC
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */

#include "dispatch_checks.h"
#include "drivers/rtc/instance.h"
#include "gd32f403_bkp.h"
#include "gd32f403_pmu.h"
#include "gd32f403_rcu.h"
#include "gd32f403_rtc.h"
#include "nexus/arch/arch.h"
#include "nexus/io/rtc_aux.h"
#include "system.h"

#define RTC_APB_GATES  (RCU_APB1EN_PMUEN | RCU_APB1EN_BKPIEN)
#define RTC_APB_RESETS (RCU_APB1RST_PMURST | RCU_APB1RST_BKPIRST)
#define RTC_EVENTS     (RTC_CTL_OVIF | RTC_CTL_ALRMIF | RTC_CTL_SCIF)
#define SYNC_US        UINT32_C(12000)
#define SYNC_POLLS     UINT32_C(8192)
#define BACKUP_WORDS   UINT8_C(42)

enum { OWN_APB = 1U, OWN_WRITE = 2U, LIVE = 4U };

#ifndef NX_GD403_RTC_RAM_START
extern uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
#define NX_GD403_RTC_RAM_START ((uintptr_t)__nx_primary_region_start)
#define NX_GD403_RTC_RAM_END   ((uintptr_t)__nx_primary_region_end)
#endif

static bool storage(const void* pointer, size_t bytes, size_t alignment) {
    const uintptr_t address = (uintptr_t)pointer;
    const uintptr_t end = NX_GD403_RTC_RAM_END;
    return nx_io_dispatch_span(pointer, bytes, alignment) &&
           address >= NX_GD403_RTC_RAM_START && address < end &&
           bytes <= end - address;
}

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool retained_source(void) {
    const uint32_t selected = RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB |
                              RCU_RTCSRC_LXTAL | RCU_BDCTL_RTCEN;
    const uint32_t mask = RCU_BDCTL_LXTALEN | RCU_BDCTL_LXTALSTB |
                          RCU_BDCTL_LXTALBPS | RCU_BDCTL_RTCSRC |
                          RCU_BDCTL_RTCEN | RCU_BDCTL_BKPRST;
    return (RCU_BDCTL & mask) == selected;
}

static bool apb_live(void) {
    return (RCU_APB1EN & RTC_APB_GATES) == RTC_APB_GATES &&
           (RCU_APB1RST & RTC_APB_RESETS) == 0U;
}

static bool write_access(bool enable) {
    const uint32_t protected = PMU_CTL_BKPWEN | PMU_CTL_WURST | PMU_CTL_STBRST;
    const uint32_t selected = enable ? PMU_CTL_BKPWEN : 0U;
    /* Status-reset bits must receive zero while changing backup access. */
    PMU_CTL = (PMU_CTL & ~protected) | selected;
    nx_arch_dsb();
    return (PMU_CTL & PMU_CTL_BKPWEN) == selected;
}

nx_result_t nx_gd403_rtc_close(nx_gd403_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!storage(state, sizeof(*state), _Alignof(nx_gd403_rtc_t)))
        return NX_ERROR_INVALID;

    state->effects &= (uint8_t)~LIVE;
    if ((state->effects & OWN_WRITE) != 0U) {
        if (!apb_live() || !write_access(false))
            return NX_ERROR_IO;
        state->effects &= (uint8_t)~OWN_WRITE;
    }
    if ((state->effects & OWN_APB) != 0U) {
        RCU_APB1EN &= ~(uint32_t)RTC_APB_GATES;
        nx_arch_dsb();
        if ((RCU_APB1EN & RTC_APB_GATES) != 0U)
            return NX_ERROR_IO;
    }
    state->effects = 0U;
    return NX_SUCCESS;
}

static nx_result_t unwind(nx_gd403_rtc_t* state, nx_result_t primary) {
    return nx_gd403_rtc_close(state) == NX_SUCCESS ? primary : NX_ERROR_IO;
}

static nx_result_t wait_for(uint32_t flag, nx_time_us_t until) {
    for (uint32_t poll = 0U; poll < SYNC_POLLS; ++poll) {
        if (!apb_live() || !retained_source() || !nx_gd403_system_ready())
            return NX_ERROR_IO;
        if (nx_deadline_expired(until, nx_time_now_us()))
            break;
        if ((RTC_CTL & flag) != 0U)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

nx_result_t nx_gd403_rtc_prepare(nx_gd403_rtc_t* state) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!storage(state, sizeof(*state), _Alignof(nx_gd403_rtc_t)))
        return NX_ERROR_INVALID;
    if (state->effects != 0U || (RCU_APB1EN & RTC_APB_GATES) != 0U ||
        (RCU_APB1RST & RTC_APB_RESETS) != 0U)
        return NX_ERROR_BUSY;
    if (!retained_source() || !nx_gd403_system_ready())
        return NX_ERROR_STATE;

    nx_time_us_t until;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), SYNC_US, &until);
    if (result != NX_SUCCESS)
        return result;
    state->effects = OWN_APB;
    RCU_APB1EN |= RTC_APB_GATES;
    nx_arch_dsb();
    if (!apb_live())
        return unwind(state, NX_ERROR_IO);
    if ((PMU_CTL & PMU_CTL_BKPWEN) != 0U)
        return unwind(state, NX_ERROR_BUSY);

    result = wait_for(RTC_CTL_LWOFF, until);
    if (result != NX_SUCCESS)
        return unwind(state, result);
    if ((RTC_CTL & RTC_CTL_CMF) != 0U)
        return unwind(state, NX_ERROR_BUSY);

    state->effects |= OWN_WRITE;
    if (!write_access(true))
        return unwind(state, NX_ERROR_IO);
    /* RM 15.3.2 and 15.4.2: force fresh APB synchronization, preserving
     * alarm, overflow and second events even if one arrived mid-prepare. */
    RTC_CTL = RTC_EVENTS;
    nx_arch_dsb();
    if (!write_access(false))
        return unwind(state, NX_ERROR_IO);
    state->effects &= (uint8_t)~OWN_WRITE;

    result = wait_for(RTC_CTL_RSYNF, until);
    if (result != NX_SUCCESS)
        return unwind(state, result);
    state->effects |= LIVE;
    return NX_SUCCESS;
}

static bool rtc_ready(void) {
    const uint32_t required = RTC_CTL_LWOFF | RTC_CTL_RSYNF;
    return apb_live() && retained_source() &&
           (PMU_CTL & PMU_CTL_BKPWEN) == 0U &&
           (RTC_CTL & (required | RTC_CTL_CMF)) == required;
}

static nx_result_t read_ready(const nx_gd403_rtc_t* state, uint32_t* out,
                              bool valid) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!valid || !storage(state, sizeof(*state), _Alignof(nx_gd403_rtc_t)) ||
        !storage(out, sizeof(*out), _Alignof(uint32_t)) ||
        nx_io_dispatch_overlap(out, sizeof(*out), state, sizeof(*state)))
        return NX_ERROR_INVALID;
    if ((state->effects & LIVE) == 0U)
        return NX_ERROR_STATE;
    return rtc_ready() ? NX_SUCCESS : NX_ERROR_IO;
}

static nx_result_t backup_read(void* context, uint8_t index, uint32_t* out) {
    const nx_result_t admission =
        read_ready(context, out, index < BACKUP_WORDS);
    if (admission != NX_SUCCESS)
        return admission;
    const uint32_t value =
        bkp_read_data((bkp_data_register_enum)(BKP_DATA_0 + index));
    if (!rtc_ready())
        return NX_ERROR_IO;
    *out = value;
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    return nx_gd403_rtc_close(context);
}

static const nx_rtc_aux_ops_t backup_ops = {.backup_read = backup_read};
const nx_rtc_ops_t nx_gd403_rtc_ops = {.stop = stop, .auxiliary = &backup_ops};

#ifdef NX_GD403_RTC_RAW_COUNTER
#define COUNTER_ATTEMPTS  3U
#define COUNTER_BUDGET_US UINT32_C(1000)

static nx_result_t counter_read(void* context, uint32_t* out) {
    const nx_result_t admission = read_ready(context, out, true);
    if (admission != NX_SUCCESS)
        return admission;

    nx_time_us_t deadline;
    if (nx_deadline_finite_after(nx_time_now_us(), COUNTER_BUDGET_US,
                                 &deadline) != NX_SUCCESS)
        return NX_ERROR_TIMEOUT;

    /* RM §15.3.2: the two halves may cross an APB resynchronization or carry.
     * A single SPL low/high sample cannot detect a carry between the reads. */
    for (unsigned attempt = 0U; attempt < COUNTER_ATTEMPTS; ++attempt) {
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            break;
        const uint32_t high = RTC_CNTH & UINT16_MAX;
        const uint32_t low = RTC_CNTL & UINT16_MAX;
        const uint32_t second_high = RTC_CNTH & UINT16_MAX;
        if (!rtc_ready())
            return NX_ERROR_IO;
        if (high == second_high) {
            if (nx_deadline_expired(deadline, nx_time_now_us()))
                break;
            *out = (high << 16U) | low;
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}

static const nx_rtc_aux_ops_t counter_ops = {
    .backup_read = backup_read,
    .counter_read = counter_read,
};
const nx_rtc_ops_t nx_gd403_rtc_counter_ops = {
    .stop = stop,
    .auxiliary = &counter_ops,
};
#endif
