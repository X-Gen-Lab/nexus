/**
 * \file            main.c
 * \brief           Poll the selected retained GD32F470 Alarm B
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */

#include "nexus/io/rtc_aux.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;

    const nx_rtc_port_t* calendar = nx_factory_rtc_ref(NX_RTC_REF_CALENDAR);
    const nx_rtc_alarm_t pattern = {15U, 12U, 30U, 0U};
    uint32_t events;
    nx_rtc_snapshot_t snapshot;
    const bool ok =
        nx_rtc_port_read(calendar, &snapshot) == NX_SUCCESS &&
        nx_rtc_port_events(calendar, &events) == NX_SUCCESS &&
        nx_rtc_port_acknowledge(calendar, events) == NX_SUCCESS &&
        nx_rtc_port_alarm_b(calendar, true, &pattern) == NX_SUCCESS &&
        nx_rtc_port_events(calendar, &events) == NX_SUCCESS &&
        nx_rtc_port_acknowledge(calendar, events) == NX_SUCCESS &&
        nx_rtc_port_alarm_b(calendar, false, &pattern) == NX_SUCCESS;

    return nx_platform_stop() == NX_SUCCESS && ok ? 0 : 2;
}
