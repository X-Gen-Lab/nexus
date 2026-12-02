/**
 * \file gd_exti_ops.c
 * \brief Concrete GD32 EXTI table for the selected family implementation.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd_exti.h"

const nx_exti_ops_t nx_gd_exti_ops = {.read = nx_gd_exti_read,
                                      .stop = nx_gd_exti_stop,
                                      .level = nx_gd_exti_level};
