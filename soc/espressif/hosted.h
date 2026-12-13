/**
 * \file            hosted.h
 * \brief           Shared task-context and synchronous storage validation.
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_HOSTED_H
#define NEXUS_ESP_HOSTED_H
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nexus/arch/arch.h"
#include "nexus/espressif/peripherals.h"

/** \brief IDF setup and blocking operations need an unmasked task. */
static inline bool nx_esp_task(void) {
    return !nx_arch_in_isr() && !nx_arch_irq_is_masked() &&
           xTaskGetSchedulerState() == taskSCHEDULER_RUNNING;
}

/** \brief Validate intervals before any reads, writes or addition. */
static inline bool nx_esp_separate(const void* a, size_t an, const void* b,
                                   size_t bn) {
    uintptr_t x = (uintptr_t)a;
    uintptr_t y = (uintptr_t)b;
    return a != NULL && b != NULL && an <= UINTPTR_MAX - x &&
           bn <= UINTPTR_MAX - y && (x + an <= y || y + bn <= x);
}

/** \brief Reject progress aliasing with control or payload. */
static inline bool nx_esp_span(const void* owner, size_t size, const void* data,
                               size_t length, const size_t* count) {
    return nx_esp_separate(owner, size, data, length) &&
           nx_esp_separate(data, length, count, sizeof(*count));
}
#endif
