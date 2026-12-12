/**
 * \file            clock_168.h
 * \brief           F403ZET6 cold 25 MHz crystal clock contract
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_CLOCK_168_H
#define NX_GD403_CLOCK_168_H

#include "nexus/core/status.h"

#include <stdbool.h>
#include <stdint.h>

#define NX_GD403_PLL168_HZ UINT32_C(168000000)

bool nx_gd403_clock_168_held(void);
bool nx_gd403_clock_168_ready(void);
nx_result_t nx_gd403_clock_168_start(void);
nx_result_t nx_gd403_clock_168_release(void);

#endif /* NX_GD403_CLOCK_168_H */
