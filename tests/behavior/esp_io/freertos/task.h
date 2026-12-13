/**
 * \file            task.h
 * \brief           IDF scheduler state for task-context tests.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_ESP_IO_TASK_H
#define NEXUS_TEST_ESP_IO_TASK_H
#ifdef __cplusplus
extern "C" {
#endif
#define taskSCHEDULER_RUNNING 2
int xTaskGetSchedulerState(void);
#ifdef __cplusplus
}
#endif
#endif
