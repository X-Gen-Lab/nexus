/**
 * \file            model.h
 * \brief           Routed LCD halfword bus transactions
 * \author          Nexus Team
 */
#ifndef NX_TEST_GD_LCD8080_H
#define NX_TEST_GD_LCD8080_H
#include "../exmc/model.h"
#ifdef __cplusplus
extern "C" {
#endif
uint16_t nx_test_gd_lcd_read(uint32_t address);
void nx_test_gd_lcd_write(uint32_t address, uint16_t word);
#ifdef __cplusplus
}
#endif
#define NX_GD_LCD_RAM_START     UINT32_C(0x20000000)
#define NX_GD_LCD_RAM_END       UINT32_C(0x20030000)
#define NX_GD_LCD_FLASH_START   UINT32_C(0x08000000)
#define NX_GD_LCD_FLASH_END     UINT32_C(0x080c0000)
#define NX_GD_LCD_READ16(a)     nx_test_gd_lcd_read(a)
#define NX_GD_LCD_WRITE16(a, w) nx_test_gd_lcd_write(a, w)
#endif
