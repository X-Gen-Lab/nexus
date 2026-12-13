/**
 * \file            FreeRTOS.h
 * \brief           Deterministic IDF task, queue and latch boundary
 * \author          Nexus Team
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
typedef uint8_t StackType_t;
typedef struct {
    unsigned count;
} StaticQueue_t;
typedef StaticQueue_t StaticSemaphore_t;
typedef StaticQueue_t* SemaphoreHandle_t;
typedef StaticQueue_t* QueueHandle_t;
typedef struct {
    unsigned depth;
} StaticTask_t;
typedef StaticTask_t* TaskHandle_t;
typedef enum { eRunning, eSuspended } eTaskState;
#define configMAX_PRIORITIES                  25U
#define configSTACK_DEPTH_TYPE                uint32_t
#define configMINIMAL_STACK_SIZE              1536U
#define configTICK_RATE_HZ                    100U
#define configMAX_SYSCALL_INTERRUPT_PRIORITY  1
#define configUSE_TASK_NOTIFICATIONS          1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES 1U
typedef enum { eIncrement } eNotifyAction;
uint32_t ulTaskNotifyTakeIndexed(unsigned, int, TickType_t);
int xTaskNotifyIndexed(TaskHandle_t, unsigned, uint32_t, eNotifyAction);
int xTaskNotifyIndexedFromISR(TaskHandle_t, unsigned, uint32_t, eNotifyAction,
                              int*);
#define pdTRUE                    1
#define pdFALSE                   0
#define portMAX_DELAY             UINT32_MAX
#define portBYTE_ALIGNMENT        16U
#define portPRIVILEGE_BIT         0
#define portYIELD_FROM_ISR(x)     ((void)(x))
#define taskYIELD()               ((void)0)
#define taskSCHEDULER_RUNNING     1
#define taskSCHEDULER_NOT_STARTED 0
#define taskSCHEDULER_SUSPENDED   2
void nx_freertos_assert_failed(const char*, unsigned);
#define configNUMBER_OF_CORES 2
int xPortGetCoreID(void);
TaskHandle_t xTaskCreateStaticPinnedToCore(void (*)(void*), const char*,
                                           uint32_t, void*, unsigned,
                                           StackType_t*, StaticTask_t*, int);
int xTaskGetSchedulerState(void);
TaskHandle_t xTaskGetCurrentTaskHandle(void);
TaskHandle_t xTaskCreateStatic(void (*)(void*), const char*, uint32_t, void*,
                               unsigned, StackType_t*, StaticTask_t*);
void vTaskDelete(TaskHandle_t);
void vTaskSuspend(TaskHandle_t);
void vTaskDelay(TickType_t);
void vTaskStartScheduler(void);
void vTaskSuspendAll(void);
int xTaskResumeAll(void);
eTaskState eTaskGetState(TaskHandle_t);
QueueHandle_t xQueueCreateStatic(unsigned, unsigned, void*, StaticQueue_t*);
void vQueueDelete(QueueHandle_t);
unsigned uxQueueMessagesWaiting(QueueHandle_t);
int xQueueSend(QueueHandle_t, const void*, TickType_t);
int xQueueReceive(QueueHandle_t, void*, TickType_t);
SemaphoreHandle_t xSemaphoreCreateBinaryStatic(StaticSemaphore_t*);
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t*);
int xSemaphoreTake(SemaphoreHandle_t, TickType_t);
int xSemaphoreGive(SemaphoreHandle_t);
int xSemaphoreGiveFromISR(SemaphoreHandle_t, int*);
#define vSemaphoreDelete vQueueDelete
#ifdef __cplusplus
}
#endif
