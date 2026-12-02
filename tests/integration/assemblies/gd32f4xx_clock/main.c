/**
 * \file            main.c
 * \brief           Liangshan PD7 and microsecond clock consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus/io/gpio.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_gpio_port_t* led = nx_factory_gpio_ref(NX_GPIO_REF_STATUS);
    nx_time_us_t now = nx_time_now_us();
    nx_result_t written = nx_gpio_port_write(led, 128U, 128U);
    nx_result_t stopped = nx_platform_stop();
    return now != UINT64_MAX && written == NX_SUCCESS && stopped == NX_SUCCESS
               ? 0
               : 2;
}
