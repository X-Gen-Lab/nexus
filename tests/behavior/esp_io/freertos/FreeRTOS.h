/**
 * \file            FreeRTOS.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_FREERTOS_FREERTOS_H
#define NEXUS_TEST_FREERTOS_FREERTOS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define portMAX_DELAY UINT32_MAX
typedef uint32_t TickType_t;
#define configTICK_RATE_HZ 100U
#define pdMS_TO_TICKS(ms)  (((TickType_t)(ms)*configTICK_RATE_HZ) / 1000U)
int xPortGetCoreID(void);
#ifdef __cplusplus
}
#endif
#endif
