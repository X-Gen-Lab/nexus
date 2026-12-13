/**
 * \file            watchdog.c
 * \brief           Hosted WATCHDOG provider.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_task_wdt.h"
#include "hosted.h"

#if CONFIG_ESP_TASK_WDT_EN
/** \brief A TWDT feed acknowledges only this user. */
static nx_result_t feed(void* context) {
    nx_esp_watchdog_t* state = context;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->owned)
        return NX_ERROR_STATE;
    return esp_task_wdt_reset_user(state->user) == ESP_OK ? NX_SUCCESS
                                                          : NX_ERROR_IO;
}

static const nx_watchdog_ops_t s_ops = {.feed = feed};
#endif

/** \brief Subscribe to an externally configured watchdog without reprogramming
 * it. */
nx_result_t nx_esp_watchdog_init(nx_esp_watchdog_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (state->owned)
        return NX_ERROR_BUSY;
#if CONFIG_ESP_TASK_WDT_EN
    esp_task_wdt_user_handle_t user = NULL;
    if (esp_task_wdt_add_user("nexus", &user) != ESP_OK)
        return NX_ERROR_IO;
    *state = (nx_esp_watchdog_t){
        .owned = true, .ready = true, .user = user, .port = {&s_ops, state}};
    return NX_SUCCESS;
#else
    return NX_ERROR_UNSUPPORTED;
#endif
}

/** \brief Keep feed available if removal fails. */
nx_result_t nx_esp_watchdog_stop(nx_esp_watchdog_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
#if CONFIG_ESP_TASK_WDT_EN
    if (state->owned) {
        if (esp_task_wdt_delete_user(state->user) != ESP_OK)
            return NX_ERROR_IO;
        state->user = NULL;
        state->owned = false;
        state->ready = false;
    }
#endif
    return NX_SUCCESS;
}
