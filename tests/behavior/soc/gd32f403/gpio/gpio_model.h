/**
 * \file            gpio_model.h
 * \brief           External GD32F403 GPIO and RCU register storage
 * \author          Nexus Team
 */
#ifndef NX_GD403_GPIO_MODEL_H
#define NX_GD403_GPIO_MODEL_H
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"

#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_gd403_test_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_gd403_test_register(address))
#endif /* NX_GD403_GPIO_MODEL_H */
