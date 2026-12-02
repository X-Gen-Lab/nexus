/**
 * \file            model.h
 * \brief           Model external EXMC register effects
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD470_EXMC_MODEL_H
#define NX_GD470_EXMC_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
extern MPU_Type nx_test_exmc_mpu;
volatile uint32_t* nx_test_exmc_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef MPU
#define MPU (&nx_test_exmc_mpu)
#undef REG32
#define REG32(address) (*nx_test_exmc_register(address))
#endif
