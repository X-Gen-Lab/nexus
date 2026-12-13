/**
 * \file            os.c
 * \brief           IDF-backed notification and monotonic deadline.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/os/notify.h"
#include "nexus/os/storage.h"
#include "nexus/os/task.h"

static nx_notify_t event;
static volatile nx_time_us_t deadline;

/** \brief Acquire and withdraw a task-local notification. */
void app_main(void) {
    if (nx_notify_init(&event) == NX_SUCCESS) {
        deadline = nx_deadline_after(nx_os_now_us(), 1000);
        (void)nx_notify_destroy(&event);
    }
}
