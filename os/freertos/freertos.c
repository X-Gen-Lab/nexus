/**
 * \file            freertos.c
 * \brief           Thin static-object FreeRTOS adapter
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-09
 *
 * \copyright       Copyright (c) 2026 Nexus Team
 */
/* The adapter is a privileged kernel caller, never an MPU user gateway. */
#define MPU_WRAPPERS_INCLUDED_FROM_API_FILE
#include "nexus/os/freertos.h"
#include "nexus/arch/arch.h"
#include "nexus/arch/atomic.h"
#include "nexus/os/storage.h"
#include "private/context.h"
#include "private/deadline.h"
#include <limits.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_memory_utils.h"
#include "nexus/os/esp_idf.h"

/** \brief Advisory observations without scheduler or affinity changes. */
nx_idf_context_t nx_idf_context(void) {
    BaseType_t state = xTaskGetSchedulerState();
    nx_idf_context_t context = {nx_arch_in_isr(),
                                nx_arch_irq_is_masked(),
                                state != taskSCHEDULER_NOT_STARTED,
                                state == taskSCHEDULER_SUSPENDED,
                                (unsigned)xPortGetCoreID(),
                                configNUMBER_OF_CORES};
    return context;
}

/** \brief A running IDF task owns the entire acquire or release operation. */
nx_result_t nx_idf_hosted_check(const void* context,
                                nx_lifecycle_operation_t operation) {
    (void)context;
    (void)operation;
    return nx_freertos_task_context_allowed() ? NX_SUCCESS : NX_ERROR_CONTEXT;
}

_Static_assert(sizeof(StackType_t) == 1, "ESP-IDF task depths are bytes");
#define NEXUS_OS_MIN_STACK_WORDS configMINIMAL_STACK_SIZE

/** \brief Require one nonwrapping span in the internal DRAM window. */
static bool idf_storage(const void* base, size_t bytes) {
    uintptr_t start = (uintptr_t)base;
    return base != NULL && bytes != 0 && bytes <= UINTPTR_MAX - start &&
           esp_ptr_in_dram(base) &&
           esp_ptr_in_dram((const void*)(start + bytes - 1U));
}
#define NX_CONTROL_VALID(ptr, type)                                            \
    ((uintptr_t)(ptr) % _Alignof(type) == 0 && idf_storage(ptr, sizeof(type)))
#else
#define NX_CONTROL_VALID(ptr, type)                                            \
    ((ptr) != NULL && (uintptr_t)(ptr) % _Alignof(type) == 0)
/* Native kernel fixtures have no hardware CPU facts; their context model is
 * explicit in the test target. MCU consumers must supply validated facts. */
#ifndef NEXUS_CPU_EXTERNAL_IRQ_COUNT
#if defined(__arm__) || defined(__thumb__)
#error "FreeRTOS requires validated external IRQ bounds"
#else
#define NEXUS_CPU_EXTERNAL_IRQ_COUNT 240
#endif
#endif

/* Each maintained MCU port publishes its reviewed startup frame capacity.
 * The host fixture has its own explicit storage contract. */
#ifndef NEXUS_OS_MIN_STACK_WORDS
#if defined(__arm__) || defined(__thumb__)
#error "FreeRTOS requires a reviewed initial stack capacity"
#else
#define NEXUS_OS_MIN_STACK_WORDS 18U
#endif
#endif
#endif /* ESP_PLATFORM */
#ifndef NEXUS_OS_STACK_ALIGNMENT_BYTES
#define NEXUS_OS_STACK_ALIGNMENT_BYTES portBYTE_ALIGNMENT
#endif

#if defined(__arm__) || defined(__thumb__) || defined(NEXUS_FREERTOS_MODEL)
#ifndef NX_FREERTOS_PRIORITY_GROUP
#define NX_FREERTOS_PRIORITY_GROUP()                                           \
    ((*(const volatile uint32_t*)0xe000ed0cu >> 8) & 7u)
#endif
#ifndef NX_FREERTOS_IRQ_PRIORITY
#define NX_FREERTOS_IRQ_PRIORITY(exception)                                    \
    (((const volatile uint8_t*)0xe000e400u)[(exception)-16])
#endif
#endif

/** \brief Reject kernel API calls above the maintained syscall ceiling. */
bool nx_freertos_isr_allowed(void) {
#ifdef ESP_PLATFORM
    /* IDF C interrupt handlers only. High-level assembly handlers must
     * not enter the kernel or call Nexus. */
    return nx_arch_in_isr() &&
           xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
#else
    if (!nx_arch_is_privileged() || nx_arch_irq_is_masked()) {
        return false;
    }
#if defined(__arm__) || defined(__thumb__) || defined(NEXUS_FREERTOS_MODEL)
    uint32_t exception = nx_arch_exception_number();
    if (exception < 16 || exception - 16 >= NEXUS_CPU_EXTERNAL_IRQ_COUNT) {
        return false;
    }
#if NEXUS_CPU_HAS_BASEPRI
    uint32_t grouping = NX_FREERTOS_PRIORITY_GROUP();
    uint32_t maximum_grouping =
        configPRIO_BITS >= 7 ? 0u : 7u - configPRIO_BITS;
    return grouping <= maximum_grouping &&
           NX_FREERTOS_IRQ_PRIORITY(exception) >=
               configMAX_SYSCALL_INTERRUPT_PRIORITY;
#else
    /* PRIMASK excludes every configurable exception; Baseline kernels do not
     * own a BASEPRI syscall ceiling or a Mainline priority-group contract. */
    return true;
#endif
#else
    return false;
#endif
#endif /* ESP_PLATFORM */
}

/** \brief Snapshot the lock-free wake sequence. */
static uint32_t notify_arm(void* context) {
    nx_notify_t* notification = context;
    return nx_atomic_u32_load_acquire(&notification->sequence);
}

/** \brief Consume a binary latch while retaining sequence as the predicate. */
static nx_result_t notify_wait(void* context, uint32_t sequence,
                               uint64_t deadline_us) {
    nx_notify_t* notification = context;
    if (!nx_freertos_task_context_allowed() ||
        xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        return NX_ERROR_CONTEXT;
    }
    uint32_t expected = 0;
    if (!nx_atomic_u32_compare_exchange_acq_rel(&notification->waiting,
                                                &expected, 1)) {
        return NX_ERROR_BUSY;
    }
    nx_result_t result = NX_SUCCESS;
    for (;;) {
        TickType_t ticks = nx_freertos_deadline_ticks(deadline_us);
        if (ticks == 0) {
            result = NX_ERROR_TIMEOUT;
            break;
        }
        if (notify_arm(context) != sequence) {
            break;
        }
        (void)xSemaphoreTake(notification->handle, ticks);
    }
    nx_atomic_u32_store_release(&notification->waiting, 0);
    return result;
}

/** \brief Publish only after the caller has admitted its execution domain. */
static nx_result_t notify_publish(nx_notify_t* notification, bool isr) {
    if (notification == NULL || notification->handle == NULL) {
        return NX_ERROR_INVALID;
    }
    (void)nx_atomic_u32_fetch_add_release(&notification->sequence, 1);
    if (isr) {
        BaseType_t switch_required = pdFALSE;
        (void)xSemaphoreGiveFromISR(notification->handle, &switch_required);
        portYIELD_FROM_ISR(switch_required);
    } else {
        (void)xSemaphoreGive(notification->handle);
    }
    return NX_SUCCESS;
}

/** \brief Existing ports admit the backend's task or validated IRQ domain. */
static nx_result_t notify_wake(void* context) {
    bool isr = nx_arch_in_isr();
    if ((isr && !nx_freertos_isr_allowed()) ||
        (!isr && !nx_freertos_task_context_allowed())) {
        return NX_ERROR_CONTEXT;
    }
    return notify_publish(context, isr);
}

/** \brief Publish from a task or supported construction phase only. */
nx_result_t nx_notify_wake(nx_notify_t* notification) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    return notify_publish(notification, false);
}

/** \brief Reject non-IRQ callers before publishing any sequence or latch. */
nx_result_t nx_notify_wake_from_isr(nx_notify_t* notification) {
    if (!nx_freertos_isr_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    return notify_publish(notification, true);
}

/** \brief Create exactly one static notification latch. */
nx_result_t nx_notify_init(nx_notify_t* notification) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (!NX_CONTROL_VALID(notification, nx_notify_t) ||
        notification->handle != NULL) {
        return NX_ERROR_INVALID;
    }
    notification->sequence = 0;
    notification->waiting = 0;
    notification->handle = xSemaphoreCreateBinaryStatic(&notification->storage);
    return notification->handle != NULL ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Bind optional wait without forcing drivers to depend on a kernel. */
nx_wait_port_t nx_notify_port(nx_notify_t* notification) {
    if (notification == NULL || notification->handle == NULL) {
        nx_wait_port_t invalid = {0};
        return invalid;
    }
    nx_wait_port_t port = {notification, notify_arm, notify_wait, notify_wake};
    return port;
}

/** \brief Require publisher quiescence before deleting the static latch. */
nx_result_t nx_notify_destroy(nx_notify_t* notification) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (notification == NULL || notification->handle == NULL) {
        return NX_ERROR_INVALID;
    }
    if (nx_atomic_u32_load_acquire(&notification->waiting) != 0) {
        return NX_ERROR_BUSY;
    }
    vSemaphoreDelete(notification->handle);
    notification->handle = NULL;
    return NX_SUCCESS;
}

/** \brief Return completion, then park until the external joiner deletes us. */
static void task_entry(void* argument) {
    nx_task_t* task = argument;
    void (*entry)(void*) = task->entry;
    void* context = task->context;
    SemaphoreHandle_t finished = task->finished;
    /* The startup owner may discard only wrappers that have never entered.
     * Reuse the consumed entry slot instead of adding a lifecycle flag.
     */
    task->entry = NULL;
    entry(context);
    /* No task/control/context access after publication. Join deletes externally
     * so static TCB/stack are not waiting for self-delete idle reclamation. */
    (void)xSemaphoreGive(finished);
    for (;;) {
        vTaskSuspend(NULL);
    }
}

/** \brief Reject wrapping or overlapping known caller storage intervals. */
static bool storage_disjoint(const void* control, size_t control_bytes,
                             const void* storage, size_t storage_bytes) {
    uintptr_t control_begin = (uintptr_t)control;
    uintptr_t storage_begin = (uintptr_t)storage;
    if (control_bytes > UINTPTR_MAX - control_begin ||
        storage_bytes > UINTPTR_MAX - storage_begin) {
        return false;
    }
    return control_begin + control_bytes <= storage_begin ||
           storage_begin + storage_bytes <= control_begin;
}

/** \brief Retained input starts cannot alias either known writable span. */
static bool task_inputs_disjoint(const void* control, size_t control_bytes,
                                 const char* name, const void* stack,
                                 size_t stack_bytes, const void* context) {
    return name != NULL &&
           storage_disjoint(control, control_bytes, stack, stack_bytes) &&
           storage_disjoint(name, 1, control, control_bytes) &&
           storage_disjoint(name, 1, stack, stack_bytes) &&
           (context == NULL ||
            (storage_disjoint(context, 1, control, control_bytes) &&
             storage_disjoint(context, 1, stack, stack_bytes)));
}

/** \brief Validate capacity before the kernel writes its initial frame. */
static bool task_storage_valid(const char* name, const StackType_t* stack,
                               size_t stack_words, UBaseType_t priority,
                               void (*entry)(void*)) {
    if (name == NULL || name[0] == '\0' || stack == NULL || entry == NULL ||
#ifdef ESP_PLATFORM
        !idf_storage(stack, stack_words) ||
#endif
        stack_words < NEXUS_OS_MIN_STACK_WORDS || stack_words > UINT32_MAX ||
        (size_t)(configSTACK_DEPTH_TYPE)stack_words != stack_words ||
        stack_words > SIZE_MAX / sizeof(*stack) ||
        stack_words > (UINTPTR_MAX - (uintptr_t)stack) / sizeof(*stack) ||
        (uintptr_t)stack % NEXUS_OS_STACK_ALIGNMENT_BYTES != 0 ||
        priority >= configMAX_PRIORITIES) {
        return false;
    }
    return true;
}

/** \brief Select placement before publication, never migrate a live task. */
static TaskHandle_t create_task(void (*entry)(void*), const char* name,
                                configSTACK_DEPTH_TYPE depth, void* context,
                                UBaseType_t priority, StackType_t* stack,
                                StaticTask_t* control, uint32_t core) {
#ifdef ESP_PLATFORM
    if (core != UINT32_MAX) {
        return xTaskCreateStaticPinnedToCore(entry, name, depth, context,
                                             priority, stack, control,
                                             (BaseType_t)core);
    }
#else
    (void)core;
#endif
    return xTaskCreateStatic(entry, name, depth, context, priority, stack,
                             control);
}

/** \brief Create only caller-selected static task resources. */
static nx_result_t task_start(nx_task_t* task, const char* name,
                              void* stack_memory, size_t stack_bytes,
                              uint32_t priority, void (*entry)(void*),
                              void* context, uint32_t core) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    StackType_t* stack = stack_memory;
    size_t stack_words = stack_bytes / sizeof(*stack);
    if (!NX_CONTROL_VALID(task, nx_task_t) ||
        stack_bytes % sizeof(*stack) != 0 ||
        !task_inputs_disjoint(task, sizeof *task, name, stack, stack_bytes,
                              context) ||
        !task_storage_valid(name, stack, stack_words, priority, entry) ||
        task->handle != NULL || task->finished != NULL) {
        return NX_ERROR_INVALID;
    }
    task->finished = xSemaphoreCreateBinaryStatic(&task->finished_storage);
    if (task->finished == NULL) {
        return NX_ERROR_IO;
    }
    task->entry = entry;
    task->context = context;
    task->handle =
        create_task(task_entry, name, (configSTACK_DEPTH_TYPE)stack_words, task,
                    priority | portPRIVILEGE_BIT, stack, &task->control, core);
    if (task->handle == NULL) {
        vSemaphoreDelete(task->finished);
        task->finished = NULL;
        task->entry = NULL;
        task->context = NULL;
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}

/** \brief Portable task creation leaves affinity to the kernel. */
nx_result_t nx_task_start(nx_task_t* task, const char* name, void* stack,
                          size_t stack_bytes, uint32_t priority,
                          void (*entry)(void*), void* context) {
    return task_start(task, name, stack, stack_bytes, priority, entry, context,
                      UINT32_MAX);
}

#ifdef ESP_PLATFORM
/** \brief Validate against configured CPUs, including single-core builds. */
nx_result_t nx_idf_task_start_pinned(nx_task_t* task, const char* name,
                                     void* stack, size_t stack_bytes,
                                     uint32_t priority, void (*entry)(void*),
                                     void* context, uint32_t core) {
    if (core >= configNUMBER_OF_CORES) {
        return NX_ERROR_INVALID;
    }
    return task_start(task, name, stack, stack_bytes, priority, entry, context,
                      core);
}
#endif

/** \brief Remove prestart candidate references before returning caller storage.
 */
nx_result_t nx_task_discard_before_scheduler(nx_task_t* task) {
    if (!nx_freertos_task_context_allowed() ||
        xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        return NX_ERROR_CONTEXT;
    }
    if (!NX_CONTROL_VALID(task, nx_task_t) || task->handle == NULL ||
        task->finished == NULL || task->entry == NULL) {
        return NX_ERROR_INVALID;
    }
    /* The pinned single-core kernel may retain this TCB as its startup
     * candidate. Prestart suspend reselects or clears that reference; deletion
     * alone does not. The task has never run, so cleanup is synchronous.
     */
    vTaskSuspend(task->handle);
    vTaskDelete(task->handle);
    vSemaphoreDelete(task->finished);
    task->handle = NULL;
    task->finished = NULL;
    task->entry = NULL;
    task->context = NULL;
    return NX_SUCCESS;
}

/** \brief Delete a returned other task before returning reclaim permission. */
nx_result_t nx_task_join_until(nx_task_t* task, nx_time_us_t deadline) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (task == NULL) {
        return NX_ERROR_INVALID;
    }
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        return NX_ERROR_CONTEXT;
    }
    TaskHandle_t current = xTaskGetCurrentTaskHandle();
    /* The child can run before xTaskCreateStatic returns its handle to start.
     * Its static TCB identity already exists; do not publish from the child or
     * mistake this self-join window for an unused task object. */
    if (current == (TaskHandle_t)&task->control) {
        return NX_ERROR_CONTEXT;
    }
    if (task->handle == NULL) {
        return NX_ERROR_INVALID;
    }
    if (task->handle == current) {
        return NX_ERROR_CONTEXT;
    }
    for (;;) {
        TickType_t ticks = nx_freertos_deadline_ticks(deadline);
        if (xSemaphoreTake(task->finished, ticks) == pdTRUE) {
#ifdef ESP_PLATFORM
            /* IDF defers the deletion of a task executing on either core.
             * Only the wrapper suspends itself after publishing completion.
             * A third party must never resume, suspend or delete it. */
            while (eTaskGetState(task->handle) != eSuspended) {
                if (nx_deadline_expired(deadline, nx_time_now_us())) {
                    (void)xSemaphoreGive(task->finished);
                    return NX_ERROR_TIMEOUT;
                }
                vTaskDelay(1);
            }
#endif
            vTaskDelete(task->handle);
            task->handle = NULL;
            vSemaphoreDelete(task->finished);
            task->finished = NULL;
            task->entry = NULL;
            task->context = NULL;
            return NX_SUCCESS;
        }
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            return NX_ERROR_TIMEOUT;
        }
    }
}

/** \brief Create queue storage at the actual configured depth and item size. */
nx_result_t nx_queue_init(nx_queue_t* queue, void* storage,
                          size_t storage_bytes, size_t depth,
                          size_t item_size) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (!NX_CONTROL_VALID(queue, nx_queue_t) ||
#ifdef ESP_PLATFORM
        !idf_storage(storage, storage_bytes) ||
#endif
        storage == NULL || depth == 0 || item_size == 0 ||
        depth > storage_bytes / item_size || depth > UINT32_MAX ||
        item_size > UINT32_MAX ||
        !storage_disjoint(queue, sizeof *queue, storage, storage_bytes) ||
        queue->handle != NULL) {
        return NX_ERROR_INVALID;
    }
    queue->users = 0;
    queue->handle = xQueueCreateStatic(
        (UBaseType_t)depth, (UBaseType_t)item_size, storage, &queue->control);
    return queue->handle != NULL ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Delete only after external users quiesce and queued items drain. */
nx_result_t nx_queue_destroy(nx_queue_t* queue) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (queue == NULL || queue->handle == NULL) {
        return NX_ERROR_INVALID;
    }
    if (nx_atomic_u32_load_acquire(&queue->users) != 0 ||
        uxQueueMessagesWaiting(queue->handle) != 0) {
        return NX_ERROR_BUSY;
    }
    vQueueDelete(queue->handle);
    queue->handle = NULL;
    return NX_SUCCESS;
}

/** \brief Reuse a single absolute budget across bounded kernel waits. */
static nx_result_t queue_until(nx_queue_t* queue, void* item,
                               nx_time_us_t deadline, bool send) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (queue == NULL || queue->handle == NULL || item == NULL) {
        return NX_ERROR_INVALID;
    }
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        return NX_ERROR_CONTEXT;
    }
    (void)nx_atomic_u32_fetch_add_acq_rel(&queue->users, 1);
    TickType_t ticks = 0;
    nx_result_t result = NX_SUCCESS;
    for (;;) {
        BaseType_t ready = send ? xQueueSend(queue->handle, item, ticks)
                                : xQueueReceive(queue->handle, item, ticks);
        if (ready == pdTRUE) {
            break;
        }
        ticks = nx_freertos_deadline_ticks(deadline);
        if (ticks == 0) {
            result = NX_ERROR_TIMEOUT;
            break;
        }
    }
    (void)nx_atomic_u32_fetch_sub_release(&queue->users, 1);
    return result;
}

/** \brief Keep send payload borrowed only for this bounded call. */
nx_result_t nx_queue_send_until(nx_queue_t* queue, const void* item,
                                nx_time_us_t deadline) {
    return queue_until(queue, (void*)item, deadline, true);
}

/** \brief Copy receive payload only when the kernel reports readiness. */
nx_result_t nx_queue_receive_until(nx_queue_t* queue, void* item,
                                   nx_time_us_t deadline) {
    return queue_until(queue, item, deadline, false);
}

#if configUSE_TASK_NOTIFICATIONS == 1
/** \brief Snapshot only this adapter's predicate-hint sequence. */
static uint32_t direct_arm(void* context) {
    nx_freertos_direct_notify_t* notification = context;
    return nx_atomic_u32_load_acquire(&notification->sequence);
}

/** \brief Wait only in the explicitly bound receiver's exclusive slot. */
static nx_result_t direct_wait(void* context, uint32_t sequence,
                               uint64_t deadline) {
    nx_freertos_direct_notify_t* notification = context;
    if (!nx_freertos_task_context_allowed() ||
        xTaskGetSchedulerState() != taskSCHEDULER_RUNNING ||
        xTaskGetCurrentTaskHandle() != notification->receiver) {
        return NX_ERROR_CONTEXT;
    }
    uint32_t expected = 0;
    if (!nx_atomic_u32_compare_exchange_acq_rel(&notification->waiting,
                                                &expected, 1)) {
        return NX_ERROR_BUSY;
    }
    nx_result_t result = NX_SUCCESS;
    for (;;) {
        TickType_t ticks = nx_freertos_deadline_ticks(deadline);
        if (ticks == 0) {
            result = NX_ERROR_TIMEOUT;
            break;
        }
        if (direct_arm(context) != sequence) {
            break;
        }
        (void)ulTaskNotifyTakeIndexed(notification->index, pdTRUE, ticks);
    }
    nx_atomic_u32_store_release(&notification->waiting, 0);
    return result;
}

/** \brief Release-publish a hint before notifying the bound receiver. */
static nx_result_t direct_wake(void* context) {
    nx_freertos_direct_notify_t* notification = context;
    bool isr = nx_arch_in_isr();
    if ((isr && !nx_freertos_isr_allowed()) ||
        (!isr && !nx_freertos_task_context_allowed())) {
        return NX_ERROR_CONTEXT;
    }
    (void)nx_atomic_u32_fetch_add_release(&notification->sequence, 1);
    if (isr) {
        BaseType_t switch_required = pdFALSE;
        (void)xTaskNotifyIndexedFromISR(notification->receiver,
                                        notification->index, 0, eIncrement,
                                        &switch_required);
        portYIELD_FROM_ISR(switch_required);
    } else {
        (void)xTaskNotifyIndexed(notification->receiver, notification->index, 0,
                                 eIncrement);
    }
    return NX_SUCCESS;
}
#endif

/** \brief Bind explicit receiver storage without allocating a semaphore. */
nx_result_t
nx_freertos_direct_notify_init(nx_freertos_direct_notify_t* notification,
                               TaskHandle_t receiver, UBaseType_t index) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
#if configUSE_TASK_NOTIFICATIONS == 1
    if (!NX_CONTROL_VALID(notification, nx_freertos_direct_notify_t) ||
        receiver == NULL || notification->receiver != NULL ||
        index >= configTASK_NOTIFICATION_ARRAY_ENTRIES) {
        return NX_ERROR_INVALID;
    }
    notification->receiver = receiver;
    notification->index = index;
    notification->sequence = 0;
    notification->waiting = 0;
    return NX_SUCCESS;
#else
    (void)notification;
    (void)receiver;
    (void)index;
    return NX_ERROR_UNSUPPORTED;
#endif
}

/** \brief Unsupported profiles expose an invalid port, never a kernel call. */
nx_wait_port_t
nx_freertos_direct_notify_port(nx_freertos_direct_notify_t* notification) {
#if configUSE_TASK_NOTIFICATIONS == 1
    if (NX_CONTROL_VALID(notification, nx_freertos_direct_notify_t) &&
        notification->receiver != NULL) {
        nx_wait_port_t port = {notification, direct_arm, direct_wait,
                               direct_wake};
        return port;
    }
#else
    (void)notification;
#endif
    nx_wait_port_t invalid = {0};
    return invalid;
}

/** \brief Quiescence is external; the active-wait check is only a guard. */
nx_result_t
nx_freertos_direct_notify_destroy(nx_freertos_direct_notify_t* notification) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
#if configUSE_TASK_NOTIFICATIONS == 1
    if (!NX_CONTROL_VALID(notification, nx_freertos_direct_notify_t) ||
        notification->receiver == NULL) {
        return NX_ERROR_INVALID;
    }
    if (nx_atomic_u32_load_acquire(&notification->waiting) != 0) {
        return NX_ERROR_BUSY;
    }
    notification->receiver = NULL;
    return NX_SUCCESS;
#else
    (void)notification;
    return NX_ERROR_UNSUPPORTED;
#endif
}

/** \brief Create an explicit permanent task without any join-only storage. */
static nx_result_t permanent_task_start(nx_permanent_task_t* task,
                                        const char* name, void* stack_memory,
                                        size_t stack_bytes, uint32_t priority,
                                        void (*entry)(void*), void* context,
                                        uint32_t core) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    StackType_t* stack = stack_memory;
    size_t stack_words = stack_bytes / sizeof(*stack);
    if (!NX_CONTROL_VALID(task, nx_permanent_task_t) ||
        stack_bytes % sizeof(*stack) != 0 ||
        !task_inputs_disjoint(task, sizeof *task, name, stack, stack_bytes,
                              context) ||
        !task_storage_valid(name, stack, stack_words, priority, entry) ||
        task->handle != NULL) {
        return NX_ERROR_INVALID;
    }
    task->handle =
        create_task(entry, name, (configSTACK_DEPTH_TYPE)stack_words, context,
                    priority | portPRIVILEGE_BIT, stack, &task->control, core);
    return task->handle != NULL ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Portable task creation leaves affinity to the kernel. */
nx_result_t nx_permanent_task_start(nx_permanent_task_t* task, const char* name,
                                    void* stack, size_t stack_bytes,
                                    uint32_t priority, void (*entry)(void*),
                                    void* context) {
    return permanent_task_start(task, name, stack, stack_bytes, priority, entry,
                                context, UINT32_MAX);
}

#ifdef ESP_PLATFORM
/** \brief Validate against configured CPUs, including single-core builds. */
nx_result_t nx_idf_permanent_task_start_pinned(nx_permanent_task_t* task,
                                               const char* name, void* stack,
                                               size_t stack_bytes,
                                               uint32_t priority,
                                               void (*entry)(void*),
                                               void* context, uint32_t core) {
    if (core >= configNUMBER_OF_CORES) {
        return NX_ERROR_INVALID;
    }
    return permanent_task_start(task, name, stack, stack_bytes, priority, entry,
                                context, core);
}
#endif

/** \brief Create one caller-owned binary latch, not a universal waiter pool. */
nx_result_t nx_channel_waiter_init(nx_channel_waiter_t* waiter) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (!NX_CONTROL_VALID(waiter, nx_channel_waiter_t) ||
        waiter->handle != NULL) {
        return NX_ERROR_INVALID;
    }
    waiter->active = 0;
    waiter->next = NULL;
    waiter->handle = xSemaphoreCreateBinaryStatic(&waiter->storage);
    return waiter->handle != NULL ? NX_SUCCESS : NX_ERROR_IO;
}

/** \brief Reject reclamation while the waiter remains linked or borrowed. */
nx_result_t nx_channel_waiter_destroy(nx_channel_waiter_t* waiter) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (waiter == NULL || waiter->handle == NULL) {
        return NX_ERROR_INVALID;
    }
    if (nx_atomic_u32_load_acquire(&waiter->active) != 0) {
        return NX_ERROR_BUSY;
    }
    vSemaphoreDelete(waiter->handle);
    waiter->handle = NULL;
    return NX_SUCCESS;
}

/** \brief Couple an exact raw queue with explicitly budgeted waiters. */
nx_result_t nx_channel_init(nx_channel_t* queue, void* storage,
                            size_t storage_bytes, size_t depth,
                            size_t item_size, size_t maximum_waiters) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (!NX_CONTROL_VALID(queue, nx_channel_t) || maximum_waiters == 0 ||
        maximum_waiters > UINT32_MAX || item_size == 0 ||
        depth > storage_bytes / item_size ||
        !storage_disjoint(queue, sizeof *queue, storage, storage_bytes)) {
        return NX_ERROR_INVALID;
    }
    nx_result_t result =
        nx_queue_init(&queue->queue, storage, storage_bytes, depth, item_size);
    if (result == NX_SUCCESS) {
#ifdef ESP_PLATFORM
        queue->guard = xSemaphoreCreateMutexStatic(&queue->guard_storage);
        if (queue->guard == NULL) {
            vQueueDelete(queue->queue.handle);
            queue->queue.handle = NULL;
            return NX_ERROR_IO;
        }
#endif
        queue->send_waiters = NULL;
        queue->receive_waiters = NULL;
        queue->maximum_waiters = (uint32_t)maximum_waiters;
        queue->closed = false;
    }
    return result;
}

/** \brief Call under the task scheduling guard; registration is bounded. */
static void queue_broadcast(nx_channel_waiter_t* waiter) {
    for (; waiter != NULL; waiter = waiter->next) {
        /* A full binary latch still covers wake-before-sleep. */
        (void)xSemaphoreGive(waiter->handle);
    }
}

/** \brief Unlink before releasing active storage; close holds the same guard.
 */
static void queue_unregister(nx_channel_waiter_t** head,
                             nx_channel_waiter_t* waiter) {
    while (*head != NULL) {
        if (*head == waiter) {
            *head = waiter->next;
            waiter->next = NULL;
            break;
        }
        head = &(*head)->next;
    }
}

/** \brief IDF scheduler suspension is core-local. Use a per-channel mutex. */
static void channel_lock(nx_channel_t* queue) {
#ifdef ESP_PLATFORM
    while (xSemaphoreTake(queue->guard, portMAX_DELAY) != pdTRUE) {
        /* A registered waiter cannot return without unlinking itself. */
    }
#else
    (void)queue;
    vTaskSuspendAll();
#endif
}

/** \brief End the task-only critical section before blocking on a latch. */
static void channel_unlock(nx_channel_t* queue) {
#ifdef ESP_PLATFORM
    (void)xSemaphoreGive(queue->guard);
#else
    (void)queue;
    (void)xTaskResumeAll();
#endif
}

/** \brief Keep admission, transfer and wake publication serialized. */
static nx_result_t closable_transfer(nx_channel_t* queue, void* item,
                                     nx_time_us_t deadline,
                                     nx_channel_waiter_t* waiter, bool send) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (queue == NULL || queue->queue.handle == NULL || item == NULL ||
        waiter == NULL || waiter->handle == NULL ||
        queue->maximum_waiters == 0) {
        return NX_ERROR_INVALID;
    }
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        return NX_ERROR_CONTEXT;
    }
    uint32_t expected = 0;
    if (!nx_atomic_u32_compare_exchange_acq_rel(&waiter->active, &expected,
                                                1)) {
        return NX_ERROR_BUSY;
    }
    (void)xSemaphoreTake(waiter->handle, 0);

    nx_channel_waiter_t** head =
        send ? &queue->send_waiters : &queue->receive_waiters;
    bool registered = false;
    bool expired = false;
    nx_result_t result = NX_ERROR_BUSY;
#ifdef ESP_PLATFORM
    while (xSemaphoreTake(queue->guard, nx_freertos_deadline_ticks(deadline)) !=
           pdTRUE) {
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            nx_atomic_u32_store_release(&waiter->active, 0);
            return NX_ERROR_TIMEOUT;
        }
    }
#else
    channel_lock(queue);
#endif
    if (queue->queue.users >= queue->maximum_waiters) {
        channel_unlock(queue);
        nx_atomic_u32_store_release(&waiter->active, 0);
        return NX_ERROR_BUSY;
    }
    ++queue->queue.users;
    for (;;) {
        if (send && queue->closed) {
            result = NX_ERROR_CANCELLED;
            break;
        }
        BaseType_t ready = send ? xQueueSend(queue->queue.handle, item, 0)
                                : xQueueReceive(queue->queue.handle, item, 0);
        if (ready == pdTRUE) {
            queue_broadcast(send ? queue->receive_waiters
                                 : queue->send_waiters);
            result = NX_SUCCESS;
            break;
        }
        if (queue->closed) {
            result = NX_ERROR_CANCELLED;
            break;
        }
        if (expired) {
            result = NX_ERROR_TIMEOUT;
            break;
        }
#ifdef ESP_PLATFORM
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            result = NX_ERROR_TIMEOUT;
            break;
        }
#endif
        if (!registered) {
            waiter->next = *head;
            *head = waiter;
            registered = true;
        }
        channel_unlock(queue);
        TickType_t ticks = nx_freertos_deadline_ticks(deadline);
        expired = ticks == 0;
        if (!expired) {
            (void)xSemaphoreTake(waiter->handle, ticks);
        }
        channel_lock(queue);
    }
    if (registered) {
        queue_unregister(head, waiter);
    }
    --queue->queue.users;
    channel_unlock(queue);
    nx_atomic_u32_store_release(&waiter->active, 0);
    return result;
}

/** \brief Every send shares admission serialization with close. */
nx_result_t nx_channel_send_until(nx_channel_t* queue, const void* item,
                                  nx_time_us_t deadline,
                                  nx_channel_waiter_t* waiter) {
    return closable_transfer(queue, (void*)item, deadline, waiter, true);
}

/** \brief Closed queues retain admitted items until consumers drain them. */
nx_result_t nx_channel_receive_until(nx_channel_t* queue, void* item,
                                     nx_time_us_t deadline,
                                     nx_channel_waiter_t* waiter) {
    return closable_transfer(queue, item, deadline, waiter, false);
}

/** \brief Close admission and latch every registered wake under one guard. */
nx_result_t nx_channel_close(nx_channel_t* queue) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (queue == NULL || queue->queue.handle == NULL) {
        return NX_ERROR_INVALID;
    }
    channel_lock(queue);
    queue->closed = true;
    queue_broadcast(queue->send_waiters);
    queue_broadcast(queue->receive_waiters);
    channel_unlock(queue);
    return NX_SUCCESS;
}

/** \brief Quiescence, close and drain are all required before deletion. */
nx_result_t nx_channel_destroy(nx_channel_t* queue) {
    if (!nx_freertos_task_context_allowed()) {
        return NX_ERROR_CONTEXT;
    }
    if (queue == NULL || queue->queue.handle == NULL) {
        return NX_ERROR_INVALID;
    }
    channel_lock(queue);
    bool busy = !queue->closed || queue->queue.users != 0 ||
                queue->send_waiters != NULL || queue->receive_waiters != NULL ||
                uxQueueMessagesWaiting(queue->queue.handle) != 0;
    channel_unlock(queue);
    if (busy) {
        return NX_ERROR_BUSY;
    }
#ifdef ESP_PLATFORM
    vSemaphoreDelete(queue->guard);
    queue->guard = NULL;
#endif
    vQueueDelete(queue->queue.handle);
    queue->queue.handle = NULL;
    return NX_SUCCESS;
}
