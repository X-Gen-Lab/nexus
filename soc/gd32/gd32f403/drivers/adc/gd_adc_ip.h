/**
 * \file            gd_adc_ip.h
 * \brief           GD32F403 ADC0 clock, trigger, sample and pad encoding
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_ADC_IP_H
#define NX_GD_ADC_IP_H
#include "gd32f403_adc.h"
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gd_adc.h"
#include "system.h"
#define GD_ADC_SYSTEM_READY nx_gd403_system_ready
#define GD_ADC_PAD_GATE     (RCU_APB2EN & RCU_APB2EN_PCEN)
#define GD_ADC_FLAGS        (ADC_STAT_EOC | ADC_STAT_STRC)
#define GD_ADC_OVERRUN      0U
#define GD_ADC_TRIGGER      (ADC_CTL1_ETERC | ADC0_1_2_EXTTRIG_ROUTINE_NONE)
#define GD_ADC_SAMPLE       ADC_SAMPLETIME_239POINT5
#define GD_ADC_WARMUP_US    5U
#define GD_ADC_CLOCK_HZ     4000000U
#define GD_ADC_SCAN_CLOCKS  252U
#define GD_ADC_EXTENT       0x84U
bool nx_gd_adc_clock_profile(void);
bool nx_gd_adc_pad_correct(void);
void nx_gd_adc_connect(nx_gd_adc_t* state);
bool nx_gd_adc_restore(const nx_gd_adc_t* state);
bool nx_gd_adc_data_ready(nx_time_us_t eoc_time, nx_time_us_t now);
#endif
