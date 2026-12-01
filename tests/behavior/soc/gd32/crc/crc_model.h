/**
 * \file            crc_model.h
 * \brief           External GD32 calculator register and clock storage
 * \author          Nexus Team
 */
#ifndef NX_GD_CRC_MODEL_H
#define NX_GD_CRC_MODEL_H
#ifdef __cplusplus
extern "C" {
#endif
#if defined(GD32F403)
#include "gd32f403_crc.h"
#include "gd32f403_rcu.h"
#else
#include "gd32f4xx_crc.h"
#include "gd32f4xx_rcu.h"
#endif
volatile uint32_t* nx_gd_test_crc_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_gd_test_crc_register(address))
#endif /* NX_GD_CRC_MODEL_H */
