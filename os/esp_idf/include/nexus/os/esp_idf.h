/**
 * \file            esp_idf.h
 * \brief           IDF scheduler observations and static task placement
 * \author          Nexus Team
 */
#ifndef NEXUS_OS_ESP_IDF_H
#define NEXUS_OS_ESP_IDF_H
#include "nexus/core/lifecycle.h"
#include "nexus/os/task.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Diagnostic samples only. Migration may invalidate a core sample. */
typedef struct {
    bool isr;
    bool masked;
    bool scheduler_started;
    bool scheduler_suspended;
    unsigned core;
    unsigned cores;
} nx_idf_context_t;
/** \brief Read scheduler and local CPU context without claiming ownership. */
nx_idf_context_t nx_idf_context(void);
/**
 * \brief           Admit hosted lifecycle calls only from a running task.
 * \param[in]       context: Unused plan context.
 * \param[in]       operation: Lifecycle operation.
 * \return          SUCCESS or CONTEXT.
 */
nx_result_t nx_idf_hosted_check(const void* context,
                                nx_lifecycle_operation_t operation);
/**
 * \brief           Apply nx_task_start with mandatory CPU placement.
 * \param[in,out]   task: Unused static control.
 * \param[in]       name: Nonempty retained name.
 * \param[in]       stack: Aligned internal DRAM.
 * \param[in]       stack_bytes: Actual stack capacity.
 * \param[in]       priority: IDF task priority.
 * \param[in]       entry: Returning entry.
 * \param[in]       context: Borrowed through join.
 * \param[in]       core: Zero-based active CPU index.
 * \return          nx_task_start result or INVALID for absent cores.
 */
nx_result_t nx_idf_task_start_pinned(nx_task_t* task, const char* name,
                                     void* stack, size_t stack_bytes,
                                     uint32_t priority, void (*entry)(void*),
                                     void* context, uint32_t core);
/**
 * \brief           Apply nx_permanent_task_start with mandatory placement.
 * \param[in,out]   task: Unused static control.
 * \param[in]       name: Nonempty retained name.
 * \param[in]       stack: Aligned internal DRAM.
 * \param[in]       stack_bytes: Actual stack capacity.
 * \param[in]       priority: IDF task priority.
 * \param[in]       entry: Non-returning entry.
 * \param[in]       context: Borrowed for the task lifetime.
 * \param[in]       core: Zero-based active CPU index.
 * \return          nx_permanent_task_start result or INVALID for absent cores.
 */
nx_result_t nx_idf_permanent_task_start_pinned(nx_permanent_task_t* task,
                                               const char* name, void* stack,
                                               size_t stack_bytes,
                                               uint32_t priority,
                                               void (*entry)(void*),
                                               void* context, uint32_t core);
#ifdef __cplusplus
}
#endif
#endif
