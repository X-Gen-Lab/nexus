/**
 * \file            main.c
 * \brief           Pinned owner and returning peer on the hosted assembly.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nexus/arch/critical.h"
#include "nexus/esp/advanced.h"
#include "nexus/esp/memory.h"
#include "nexus/esp/socket.h"
#include "nexus/os/esp_idf.h"
#include "nexus/os/storage.h"
#include "nx_idf_bindings.h"
#include "sdkconfig.h"

#if CONFIG_ESP_MAIN_TASK_AFFINITY_NO_AFFINITY
#error "The reference owner task requires fixed CPU affinity"
#endif

_Static_assert(sizeof(nx_result_t) == 4, "Nexus result ABI");
#ifdef CONFIG_IDF_TARGET
_Static_assert(sizeof(void*) == 4, "Nexus ILP32");
#endif
static nx_task_t peer;
NX_OS_STACK_DEFINE(peer_stack, 4096);
static volatile nx_result_t observation;
static nx_esp_adc_t adc;

/** \brief Exercise a cross-core publication without sharing a peripheral. */
static void observe(void* context) {
    nx_arch_critical_enter();
    *(nx_time_us_t*)context = nx_time_now_us();
    nx_arch_critical_exit();
}

/** \brief IDF owns scheduler startup, main task affinity and termination. */
void app_main(void) {
    static nx_time_us_t sample;
    static uint8_t scratch[8];
    nx_memory_region_t region = {.base = scratch,
                                 .bytes = sizeof(scratch),
                                 .probe = nx_esp_memory_supports};
    nx_memory_lease_t lease;
    if (nx_memory_borrow(&region, 1, NX_MEMORY_BYTE, &lease) != NX_SUCCESS) {
        return;
    }
    int descriptor = -1;
    nx_byte_stream_t stream = nx_esp_socket_stream(&descriptor);
    size_t count;
    observation =
        stream.ops->read(stream.context, scratch, 1, &count, nx_os_now_us());
    if (nx_memory_return(&region, lease, NX_SUCCESS) != NX_SUCCESS) {
        return;
    }
    observation = nx_idf_task_start_pinned(
        &peer, "observer", peer_stack, sizeof(peer_stack), 2, observe, &sample,
        CONFIG_FREERTOS_NUMBER_OF_CORES - 1);
    if (observation != NX_SUCCESS) {
        return;
    }
    /* IDF deletes the owner on return. Retry with the same live receipts. */
    do {
        observation = nx_task_join_until(
            &peer, nx_deadline_after(nx_os_now_us(), 1000000));
        if (observation != NX_SUCCESS) {
            vTaskDelay(1);
        }
    } while (observation != NX_SUCCESS);
    if (sample == NX_DEADLINE_NEVER) {
        return;
    }
    observation = nx_idf_attach();
    while (nx_idf_detach() != NX_SUCCESS) {
        vTaskDelay(1);
    }
    if (observation != NX_SUCCESS) {
        return;
    }
#if CONFIG_IDF_TARGET_ESP32
    const int pin = 32;
#elif CONFIG_IDF_TARGET_ESP32C6
    const int pin = 2;
#elif CONFIG_IDF_TARGET_ESP32S3
    const int pin = 4;
#else
    const int pin = 1;
#endif
    observation = nx_esp_adc_open(&adc, pin, 0);
    if (observation == NX_SUCCESS) {
        int raw;
        observation = nx_esp_adc_read(&adc, &raw);
    }
    while (adc.retained) {
        observation = nx_esp_adc_close(&adc);
        if (observation != NX_SUCCESS) {
            vTaskDelay(1);
        }
    }
}
