/**
 * \file            main.c
 * \brief           Read an explicitly retained GD32F470 calendar
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"
/* A debugger can request one explicit rewrite of the already observed date. */
static volatile bool rewrite_observed_calendar;
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_rtc_port_t* calendar = nx_factory_rtc_ref(NX_RTC_REF_CALENDAR);
    nx_rtc_snapshot_t observed;
    nx_result_t read = nx_rtc_port_read(calendar, &observed);
    if (read == NX_SUCCESS && rewrite_observed_calendar)
        read = nx_rtc_port_set(calendar, &observed.calendar);
    const nx_result_t stopped = nx_platform_stop();
    return read == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 2;
}
