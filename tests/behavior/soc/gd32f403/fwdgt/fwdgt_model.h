/**
 * \file            fwdgt_model.h
 * \brief           External F403 watchdog register model boundary
 * \author          Nexus Team
 */
#ifndef NX_GD403_FWDGT_MODEL_H
#define NX_GD403_FWDGT_MODEL_H
#include "gd32f403.h"

#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_test_gd403_fwdgt_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_test_gd403_fwdgt_register((uint32_t)(address)))
#endif
