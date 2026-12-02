/**
 * \file            instance.h
 * \brief           GD32F403 PB6/PB7 open-drain I2C0 owner
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_I2C_INSTANCE_H
#define NX_GD403_I2C_INSTANCE_H
#include "master.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Admit a cold controller, selected 8 MHz PCLK1 and 100 kHz bus. */
nx_result_t nx_gd403_i2c_admit(nx_gd32_i2c_t* port, uint32_t pclk,
                               uint32_t rate);
/** \brief Acquire I2C0 and install the reviewed GPIO alternative function. */
nx_result_t nx_gd403_i2c_prepare(nx_gd32_i2c_t* port, uint32_t pclk,
                                 uint32_t rate);
/** \brief Stop local traffic and restore only the pads acquired by this
 * controller. */
nx_result_t nx_gd403_i2c_close(nx_gd32_i2c_t* port);
#ifdef __cplusplus
}
#endif
#endif
