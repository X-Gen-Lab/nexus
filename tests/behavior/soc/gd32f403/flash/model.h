/**
 * \file            model.h
 * \brief           External GD32F403 FMC bank and memory bus
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_FLASH_MODEL_H
#define NX_GD403_FLASH_MODEL_H
#include "gd32f403.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* gd_flash_model_reg(uint32_t address);
extern uint8_t gd_flash_model_array[];
extern uint32_t gd_flash_density, gd_flash_image_end;
extern bool gd_flash_mcu_quiet;
void gd_flash_status_clear(bool bank1, uint32_t bits);
void gd_flash_model_launch(bool erase, uint32_t offset, uint32_t value);
void gd_flash_model_tick(void);
void gd_flash_model_hard_fault(void);
void gd_flash_model_unlock(bool bank1);
void gd_flash_model_lock(bool bank1);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address)           (*gd_flash_model_reg(address))
#define NX_GD403_FLASH_MEMORY    gd_flash_model_array
#define NX_GD403_FLASH_DENSITY   gd_flash_density
#define NX_GD403_FLASH_IMAGE_END gd_flash_image_end
#define NX_GD403_FLASH_SRAM_BUFFER(pointer, length)                            \
    ((void)(pointer), (void)(length), true)
#define NX_GD403_FLASH_QUIET()           gd_flash_mcu_quiet
#define NX_GD403_FLASH_CLEAR(bank, bits) gd_flash_status_clear(bank, bits)
#define NX_GD403_FLASH_UNLOCK(bank)      gd_flash_model_unlock(bank)
#define NX_GD403_FLASH_LOCK(bank)        gd_flash_model_lock(bank)
#define NX_GD403_FLASH_LAUNCH(erase, offset, value)                            \
    gd_flash_model_launch(erase, offset, value)
#define NX_GD403_FLASH_TICK() gd_flash_model_tick()
#define NX_GD403_FLASH_PARK() gd_flash_model_hard_fault()
#endif
