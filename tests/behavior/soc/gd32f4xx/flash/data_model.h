/**
 * \file            data_model.h
 * \brief           Host hooks for GD32F470 FMC pulse and acknowledgement
 * \author          Nexus Team
 */
#ifndef NX_GD_F470_FLASH_DATA_TEST_MODEL_H
#define NX_GD_F470_FLASH_DATA_TEST_MODEL_H
#include "model.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t gd_fmc_control, gd_fmc_page, gd_fmc_page_key, gd_fmc_tick;
extern uintptr_t gd_fmc_image_end;
extern bool gd_fmc_quiet;
void gd_fmc_unlock(void);
void gd_fmc_lock(void);
void gd_fmc_launch(uint32_t offset, uint32_t value, bool erase);
void gd_fmc_progress(void);
void gd_fmc_park(void);
#ifdef __cplusplus
}
#endif

#define NX_GD_FMC_IMAGE_END    gd_fmc_image_end
#define NX_GD_FMC_QUIET()      gd_fmc_quiet
#define NX_GD_FMC_UNLOCK()     gd_fmc_unlock()
#define NX_GD_FMC_LOCK()       gd_fmc_lock()
#define NX_GD_FMC_CLEAR(flags) (gd_fmc_status &= ~(uint32_t)(flags))
#define NX_GD_FMC_PULSE_TICK   gd_fmc_tick
#define NX_GD_FMC_LAUNCH       gd_fmc_launch
#define NX_GD_FMC_PROGRESS()   gd_fmc_progress()
#define NX_GD_FMC_PARK()       gd_fmc_park()
#undef FMC_CTL
#undef FMC_PECFG
#undef FMC_PEKEY
#define FMC_CTL   gd_fmc_control
#define FMC_PECFG gd_fmc_page
#define FMC_PEKEY gd_fmc_page_key
#endif
