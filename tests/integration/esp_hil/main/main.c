/**
 * \file            main.c
 * \brief           Passive hosted lifecycle resource observations.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nexus/core/time.h"
#include "nexus/os/esp_idf.h"
#include "nx_idf_bindings.h"
#include "sdkconfig.h"
#include <inttypes.h>
#include <stdio.h>

#if CONFIG_ESP_MAIN_TASK_AFFINITY_NO_AFFINITY
#error "Use a pinned lifecycle owner"
#endif
_Static_assert(sizeof(StackType_t) == 1,
               "Stack observations require byte units");

static char identity[65];

/**
 * \brief           Emit one line. Heap samples are independent observations.
 */
static void observe(const char* phase, nx_result_t result) {
    const unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const nx_idf_context_t context = nx_idf_context();
    printf(
        "NXH1 %s %s %s %" PRIu64 " %zu %zu %zu %u %u %u %u\n", identity,
        CONFIG_IDF_TARGET, phase, nx_time_now_us(),
        heap_caps_get_free_size(caps), heap_caps_get_largest_free_block(caps),
        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
        (unsigned)uxTaskGetStackHighWaterMark(NULL), context.cores,
        context.core, (unsigned)result);
    fflush(stdout);
}

/** \brief Observe one cycle. Keep the owner alive if withdrawal fails. */
void app_main(void) {
    const esp_app_desc_t* app = esp_app_get_description();
    for (size_t i = 0; i < sizeof(app->app_elf_sha256); ++i) {
        snprintf(identity + 2 * i, 3, "%02x", (unsigned)app->app_elf_sha256[i]);
    }
    observe("READY", NX_SUCCESS);
    observe("ATTACH", nx_idf_attach());
    nx_result_t result = nx_idf_detach();
    observe("DETACH", result);
    while (result != NX_SUCCESS) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        result = nx_idf_detach();
        observe("RETRY", result);
    }
}
