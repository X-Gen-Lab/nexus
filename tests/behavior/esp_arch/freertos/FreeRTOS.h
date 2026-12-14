/**
 * \file            FreeRTOS.h
 * \brief           Narrow IDF interrupt and mux test boundary.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_ARCH_FREERTOS_H
#define NEXUS_TEST_ESP_ARCH_FREERTOS_H
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0x55u
uint32_t portSET_INTERRUPT_MASK_FROM_ISR(void);
void portCLEAR_INTERRUPT_MASK_FROM_ISR(uint32_t previous);
void portENTER_CRITICAL_SAFE(portMUX_TYPE* lock);
void portEXIT_CRITICAL_SAFE(portMUX_TYPE* lock);
bool xPortCanYield(void);
bool xPortInIsrContext(void);
#ifdef __cplusplus
}
#endif
#endif
