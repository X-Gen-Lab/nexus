/**
 * \file            main.c
 * \brief           Consume retained GD32F403 backup words through typed I/O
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

#ifdef NX_RTC_REF_COUNTER
    const nx_rtc_port_t* backup = nx_factory_rtc_ref(NX_RTC_REF_COUNTER);
    uint32_t ticks;
    if (nx_rtc_port_counter_read(backup, &ticks) != NX_SUCCESS)
        return nx_platform_stop() == NX_SUCCESS ? 3 : 4;
#else
    const nx_rtc_port_t* backup = nx_factory_rtc_ref(NX_RTC_REF_BACKUP);
#endif
    uint32_t word;
    const bool valid =
        nx_rtc_port_backup_read(backup, 9U, &word) == NX_SUCCESS &&
        nx_rtc_port_backup_read(backup, 10U, &word) == NX_SUCCESS &&
        nx_rtc_port_backup_read(backup, 41U, &word) == NX_SUCCESS &&
        word <= UINT16_MAX &&
        nx_rtc_port_backup_read(backup, 42U, &word) == NX_ERROR_INVALID;
    return nx_platform_stop() == NX_SUCCESS && valid ? 0 : 2;
}
