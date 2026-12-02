/**
 * \file            pll240.h
 * \brief           Cold 25 MHz crystal and 240 MHz PLL transaction
 * \author          Nexus Team
 */
#ifndef NX_GD32F470_PLL240_H
#define NX_GD32F470_PLL240_H
#include "gd32f4xx_provider.h"
#ifdef __cplusplus
extern "C" {
#endif
nx_platform_start_result_t nx_gd32_pll240_start(void);
bool nx_gd32_pll240_claimed(void);
bool nx_gd32_pll240_ready(void);
nx_result_t nx_gd32_pll240_release(void);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F470_PLL240_H */
