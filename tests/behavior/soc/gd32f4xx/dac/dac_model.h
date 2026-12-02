/**
 * \file            dac_model.h
 * \brief           GD32 DAC register storage with real unchanged SPL algorithms
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_DAC_MODEL_H
#define NEXUS_GD32_DAC_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_gd_dac_test_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_gd_dac_test_register(address))
#endif
