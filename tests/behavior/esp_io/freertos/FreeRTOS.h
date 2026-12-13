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
int xPortGetCoreID(void);
#ifdef __cplusplus
}
#endif
#endif
