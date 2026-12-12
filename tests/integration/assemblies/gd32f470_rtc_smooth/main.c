/**
 * \file            main.c
 * \brief           Exercise the public retained RTC smooth-calibration port
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/rtc_aux.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_rtc_port_t* const rtc = nx_factory_rtc_ref(NX_RTC_REF_CALENDAR);
    const nx_rtc_calibration_t trim = {.kind = NX_RTC_CALIBRATION_SMOOTH,
                                       .pulses = 12U,
                                       .window_seconds = 16U};
    nx_rtc_snapshot_t snapshot;
    if (!rtc || nx_rtc_port_read(rtc, &snapshot) != NX_SUCCESS)
        return 2;
    const nx_result_t programmed = nx_rtc_port_calibrate(rtc, &trim);
    if (programmed != NX_SUCCESS && programmed != NX_ERROR_BUSY)
        return 3;
    if (nx_rtc_port_read(rtc, &snapshot) != NX_SUCCESS)
        return 4;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 5;
}
