/**
 * \file            timer.c
 * \brief           Hosted TIMER provider.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/gptimer.h"
#include "hosted.h"

/** \brief Unwind only the steps still held by this receipt. */
nx_result_t nx_esp_timer_stop(nx_esp_timer_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    state->ready = false;
    if (state->running) {
        if (gptimer_stop(state->handle) != ESP_OK)
            return NX_ERROR_IO;
        state->running = false;
    }
    if (state->enabled) {
        if (gptimer_disable(state->handle) != ESP_OK)
            return NX_ERROR_IO;
        state->enabled = false;
    }
    if (state->owned) {
        if (gptimer_del_timer(state->handle) != ESP_OK)
            return NX_ERROR_IO;
        state->owned = false;
        state->handle = NULL;
    }
    return NX_SUCCESS;
}

/** \brief Reserve one independent free-running IDF timer. */
nx_result_t nx_esp_timer_init(nx_esp_timer_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (state->owned)
        return NX_ERROR_BUSY;
    const gptimer_config_t config = {.clk_src = GPTIMER_CLK_SRC_DEFAULT,
                                     .direction = GPTIMER_COUNT_UP,
                                     .resolution_hz = 1000000};
    gptimer_handle_t handle = NULL;
    if (gptimer_new_timer(&config, &handle) != ESP_OK)
        return NX_ERROR_IO;
    *state = (nx_esp_timer_t){.owned = true, .handle = handle};
    state->enabled = gptimer_enable(handle) == ESP_OK;
    state->running = state->enabled && gptimer_start(handle) == ESP_OK;
    if (!state->running) {
        (void)nx_esp_timer_stop(state);
        return NX_ERROR_IO;
    }
    state->ready = true;
    return NX_SUCCESS;
}

/** \brief A failed IDF snapshot does not alter caller output. */
nx_result_t nx_esp_timer_read(const nx_esp_timer_t* state, uint64_t* ticks) {
    if (!state || !ticks)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    uint64_t sample;
    if (gptimer_get_raw_count(state->handle, &sample) != ESP_OK)
        return NX_ERROR_IO;
    *ticks = sample;
    return NX_SUCCESS;
}
