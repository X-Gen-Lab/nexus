/**
 * \file            model.h
 * \brief           Supplier register boundary for GD32 timer and GPIO effects
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_PWM_MODEL_H
#define NX_GD32_PWM_MODEL_H
#include "gd32f4xx.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_gd_pwm_reg(uint32_t address);
void nx_gd_pwm_write(volatile uint32_t* reg, uint32_t value);
bool nx_gd_pwm_irq_busy(void);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address)              (*nx_gd_pwm_reg((uint32_t)(address)))
#define NX_GD_PWM_WRITE(reg, value) nx_gd_pwm_write(&(reg), (uint32_t)(value))
#define NX_GD_PWM_IRQ_BUSY()        nx_gd_pwm_irq_busy()
#endif /* NX_GD32_PWM_MODEL_H */
