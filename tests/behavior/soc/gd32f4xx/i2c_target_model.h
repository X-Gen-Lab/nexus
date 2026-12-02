/**
 * \file            i2c_target_model.h
 * \brief           Native boundaries for an exact linked I2C0 target image
 * \author          Nexus Team
 */
#ifndef NX_GD32_I2C_TARGET_MODEL_H
#define NX_GD32_I2C_TARGET_MODEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uintptr_t nx_gd32_model_target_ram_begin(void);
uintptr_t nx_gd32_model_target_ram_end(void);
uintptr_t nx_gd32_model_target_flash_begin(void);
uintptr_t nx_gd32_model_target_flash_end(void);
#ifdef __cplusplus
}
#endif
#define TARGET_RAM_BEGIN   nx_gd32_model_target_ram_begin()
#define TARGET_RAM_END     nx_gd32_model_target_ram_end()
#define TARGET_FLASH_BEGIN nx_gd32_model_target_flash_begin()
#define TARGET_FLASH_END   nx_gd32_model_target_flash_end()
#endif
