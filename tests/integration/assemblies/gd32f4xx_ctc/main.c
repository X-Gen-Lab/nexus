/**
 * \file            main.c
 * \brief           Collect a fresh CTC comparison against retained LXTAL
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/soc/gd32f470_ctc.h"
#include "nexus_bindings.h"

int main(void) {
    nx_platform_start_result_t run = nx_platform_start();
    if (run.primary != NX_SUCCESS || run.cleanup != NX_SUCCESS)
        return 1;
    nx_platform_start_result_t trim = nx_gd32f470_ctc_start();
    if (trim.primary != NX_SUCCESS || trim.cleanup != NX_SUCCESS)
        return 2;
    nx_gd32f470_ctc_capture_t sample;
    nx_result_t observed = nx_gd32f470_ctc_capture(
        nx_deadline_after(nx_time_now_us(), 5000U), &sample);
    nx_result_t closed = nx_gd32f470_ctc_stop();
    nx_result_t stopped = nx_platform_stop();
    return observed == NX_SUCCESS && closed == NX_SUCCESS &&
                   stopped == NX_SUCCESS
               ? 0
               : 3;
}
