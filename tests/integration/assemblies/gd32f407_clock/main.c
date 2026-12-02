/**
 * \file            main.c
 * \brief           Public clock bring-up and cold teardown witness
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus_bindings.h"

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS) {
        return 1;
    }
    const nx_time_us_t first = nx_time_now_us();
    const nx_time_us_t second = nx_time_now_us();
    const nx_result_t stop = nx_platform_stop();
    return first != UINT64_MAX && second != UINT64_MAX && second >= first &&
                   stop == NX_SUCCESS
               ? 0
               : 2;
}
