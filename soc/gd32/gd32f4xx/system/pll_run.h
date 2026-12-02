/**
 * \file            pll_run.h
 * \brief           Compile-selected GD32F4xx cold PLL transaction
 * \author          Nexus Team
 */
#ifndef NX_GD32F4XX_PLL_RUN_H
#define NX_GD32F4XX_PLL_RUN_H
#include "gd32f4xx_provider.h"

#if defined(NX_GD32_PLL168)
#define NX_GD32_PLL_RUN_APB1_HZ 42000000U
#else
#include "pll240.h"
#define NX_GD32_PLL_RUN_APB1_HZ 60000000U
#define nx_gd32_pll_run_ready   nx_gd32_pll240_ready
#endif
#define NX_GD32_PLL_RUN_TIMER_HZ (2U * NX_GD32_PLL_RUN_APB1_HZ)

#ifdef __cplusplus
extern "C" {
#endif
nx_platform_start_result_t nx_gd32_pll_run_start(void);
bool nx_gd32_pll_run_claimed(void);
bool nx_gd32_pll_run_ready(void);
nx_result_t nx_gd32_pll_run_release(void);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F4XX_PLL_RUN_H */
