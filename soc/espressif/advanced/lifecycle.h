/**
 * \file            lifecycle.h
 * \brief           Common pin claims and retryable teardown
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_ADVANCED_LIFECYCLE_H
#define NEXUS_ADVANCED_LIFECYCLE_H
#include "../pins.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nexus/esp/advanced.h"
#include "soc/soc_caps.h"

/** \brief Check execution context before slot access or driver calls. */
static inline bool esp_task_ready(void) {
    return !xPortInIsrContext() && xPortCanYield() &&
           xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
}

/** \brief Private owner identity never escapes the selected driver. */
typedef struct {
    const void* key;
    uint64_t pins;
    bool ready;
} esp_slot_t;

static inline nx_result_t claim(esp_slot_t* slot, const void* key,
                                uint64_t pins, bool* retained) {
    if (slot->key != NULL || *retained || (pins && !nx_esp_pins_claim(pins))) {
        return NX_ERROR_BUSY;
    }
    slot->key = key;
    slot->pins = pins;
    *retained = true;
    return NX_SUCCESS;
}

static inline nx_result_t sdk_result(int* raw, esp_err_t error) {
    if (error == ESP_OK)
        return NX_SUCCESS;
    *raw = error;
    if (error == ESP_ERR_TIMEOUT)
        return NX_ERROR_TIMEOUT;
    if (error == ESP_ERR_NO_MEM)
        return NX_ERROR_EXHAUSTED;
    if (error == ESP_ERR_INVALID_ARG)
        return NX_ERROR_INVALID;
    if (error == ESP_ERR_NOT_SUPPORTED)
        return NX_ERROR_UNSUPPORTED;
    return NX_ERROR_IO;
}

static inline nx_result_t release(esp_slot_t* slot, bool* retained, int* raw) {
    for (int i = 0; slot->pins && i < 64; ++i) {
        uint64_t bit = nx_esp_pin_bit(i);
        if (slot->pins & bit) {
            esp_err_t error = gpio_reset_pin(i);
            if (error != ESP_OK)
                return sdk_result(raw, error);
            nx_esp_pins_release(bit);
            slot->pins &= ~bit;
        }
    }
    slot->key = NULL;
    *retained = false;
    return NX_SUCCESS;
}

static inline bool active(const esp_slot_t* slot, const void* owner) {
    return owner && slot->key == owner && slot->ready;
}

#define NX_ESP_TRY(owner, call)                                                \
    do {                                                                       \
        esp_err_t nx_driver_error = (call);                                    \
        if (nx_driver_error != ESP_OK)                                         \
            return sdk_result(&(owner)->raw, nx_driver_error);                 \
    } while (0)

#define NX_ESP_STOP(slot, owner)                                               \
    do {                                                                       \
        if (!(owner))                                                          \
            return NX_ERROR_INVALID;                                           \
        if (!(slot).key)                                                       \
            return NX_SUCCESS;                                                 \
        if ((slot).key != (owner))                                             \
            return NX_ERROR_STATE;                                             \
        (slot).ready = false;                                                  \
    } while (0)
#endif
