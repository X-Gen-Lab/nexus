/**
 * \file            task.h
 * \brief           Host fault model for scheduler and ISR state
 * \author          Nexus Team
 */
#pragma once
#define taskSCHEDULER_RUNNING 2
int xTaskGetSchedulerState(void);
#include <stdbool.h>
bool xPortCanYield(void);
int xPortInIsrContext(void);
