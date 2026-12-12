/**
 * \file            model.h
 * \brief           External Flash register and array observations
 * \author          Nexus Team
 */
#ifndef NX_GD_FMC_TEST_MODEL_H
#define NX_GD_FMC_TEST_MODEL_H
#include "gd32f4xx_fmc.h"
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t gd_fmc_density, gd_fmc_ob0, gd_fmc_ob1, gd_fmc_status;
extern uint8_t gd_fmc_array[], gd_fmc_otp[528];
#ifdef __cplusplus
}
#endif
#define NX_GD_FMC_OTP     gd_fmc_otp
#define NX_GD_FMC_MEMORY  gd_fmc_array
#define NX_GD_FMC_DENSITY gd_fmc_density
#undef FMC_STAT
#undef FMC_OBCTL0
#undef FMC_OBCTL1
#define FMC_STAT   gd_fmc_status
#define FMC_OBCTL0 gd_fmc_ob0
#define FMC_OBCTL1 gd_fmc_ob1
#endif
