/**
 * \file            esp_task_wdt.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_TASK_WDT_H
#define NEXUS_TEST_ESP_TASK_WDT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "esp_err.h"
#define CONFIG_ESP_TASK_WDT_EN 1
typedef void* esp_task_wdt_user_handle_t;
int esp_task_wdt_add_user(const char*, void**);
int esp_task_wdt_reset_user(void*);
int esp_task_wdt_delete_user(void*);
#ifdef __cplusplus
}
#endif
#endif
