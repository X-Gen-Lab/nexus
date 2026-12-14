/**
 * \file            gptimer.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_DRIVER_GPTIMER_H
#define NEXUS_TEST_DRIVER_GPTIMER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "esp_err.h"
#define GPTIMER_CLK_SRC_DEFAULT 1
#define GPTIMER_COUNT_UP        0
typedef struct {
    int clk_src, direction, resolution_hz;
} gptimer_config_t;
typedef void* gptimer_handle_t;
int gptimer_new_timer(const gptimer_config_t*, void**);
int gptimer_enable(void*);
int gptimer_start(void*);
int gptimer_stop(void*);
int gptimer_disable(void*);
int gptimer_del_timer(void*);
int gptimer_get_raw_count(void*, uint64_t*);
#ifdef __cplusplus
}
#endif
#endif
