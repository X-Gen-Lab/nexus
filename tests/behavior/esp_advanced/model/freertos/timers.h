/**
 * \file            timers.h
 * \brief           Host fault model for deferred timer daemon commands
 * \author          Nexus Team
 */
#pragma once
#include <stdint.h>
int xTimerPendFunctionCall(void (*callback)(void*, uint32_t), void* context,
                           uint32_t value, uint32_t wait);
