/**
 * \file            model.h
 * \brief           Model external ADC0 register and sample events
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD470_ADC_MODEL_H
#define NX_GD470_ADC_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_test_adc_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_test_adc_register(address))
#endif
