/**
 * \file            lcd8080.h
 * \brief           GD32 EXMC region2 A16 16-bit settled parallel port
 * \author          Nexus Team
 */
#ifndef NX_GD_LCD8080_H
#define NX_GD_LCD8080_H
#include "exmc.h"
#include "nexus/io/parallel16.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_gd_exmc_config_t bank;
    uintptr_t data_address;
    nx_gd_exmc_timing_t write;
} nx_gd_lcd_config_t;
nx_result_t nx_gd_lcd_prepare(nx_gd_exmc_t* state,
                              const nx_gd_lcd_config_t* config);
bool nx_gd_lcd_live(const nx_gd_exmc_t* state, bool first_word);
extern const nx_parallel16_ops_t nx_gd_lcd_ops;
#ifdef __cplusplus
}
#endif
#endif
