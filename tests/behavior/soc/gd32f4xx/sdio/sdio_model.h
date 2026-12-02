/**
 * \file            sdio_model.h
 * \brief           External register access for the real supplier algorithms
 * \author          Nexus Team
 */
#ifndef NX_GD32_SDIO_MODEL_H
#define NX_GD32_SDIO_MODEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_gd_sdio_test_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#include "gd32f4xx.h"
#undef REG32
#define REG32(address) (*nx_gd_sdio_test_register((uint32_t)(address)))
#endif
