/**
 * \file            model.h
 * \brief           Model external GD32 current-reference register updates
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD470_IREF_MODEL_H
#define NX_GD470_IREF_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_test_iref_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_test_iref_register(address))
#endif
