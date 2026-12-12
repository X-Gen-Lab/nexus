/**
 * \file            model.h
 * \brief           Inject the GD32F403 EXTI withdrawal and WFI boundaries
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_STOP_MODEL_H
#define NX_GD403_STOP_MODEL_H
#include "gd32_debug.h"
#ifdef __cplusplus
extern "C" {
#endif
void nx_test_gd403_stop_wfi(void);
void nx_test_gd403_stop_irq_disable(IRQn_Type irq);
#ifdef __cplusplus
}
#endif
#undef NVIC_DisableIRQ
#define NVIC_DisableIRQ(irq) nx_test_gd403_stop_irq_disable(irq)
#define NX_GD403_STOP_WAIT() nx_test_gd403_stop_wfi()
#endif
