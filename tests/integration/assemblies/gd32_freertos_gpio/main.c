/**
 * \file            main.c
 * \brief           Run a statically owned public GPIO task on either GD32 board
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus/io/gpio.h"
#include "nexus_bindings.h"
#include "nexus_config.h"
#include "nexus_factory_strong.h"

#if defined(NEXUS_BACKEND_FREERTOS)
#include "nexus/os/storage.h"
static nx_task_t led_task;
NX_OS_STACK_DEFINE(led_stack, 1024U);
static volatile nx_result_t led_result = NX_ERROR_STATE;

/** \brief Drive one LED edge every 250 ms from a statically allocated task. */
static void blink(void* context) {
    (void)context;
    const nx_gpio_signal_t* led =
        nx_factory_gpio_signal_ref(NX_GPIO_REF_STATUS);
    bool level = true;
    for (;;) {
        led_result = nx_gpio_signal_write(led, level);
        if (led_result != NX_SUCCESS)
            return;
        led_result = nx_sleep_until(nx_deadline_after(nx_os_now_us(), 250000U));
        if (led_result != NX_SUCCESS)
            return;
        level = !level;
    }
}

/** \brief The application owns the task object, its stack, and bootstrap. */
static void bootstrap(void* context) {
    (void)context;
    led_result = nx_task_start(&led_task, "led", led_stack, sizeof(led_stack),
                               1U, blink, NULL);
}
#endif

/** \brief Start the board and enter the selected execution environment. */
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
#if defined(NEXUS_BACKEND_FREERTOS)
    (void)nx_os_run(bootstrap, NULL);
    return 2;
#else
    nx_result_t written = nx_gpio_signal_write(
        nx_factory_gpio_signal_ref(NX_GPIO_REF_STATUS), true);
    nx_result_t stopped = nx_platform_stop();
    return written == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 2;
#endif
}
