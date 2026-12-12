/**
 * \file            model.h
 * \brief           GD32 CAN register and interrupt model
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_CAN_TEST_MODEL_H
#define NX_GD32_CAN_TEST_MODEL_H
#include "can_access.h"
#if defined(GD32F403)
#include "gd32f403.h"
#else
#include "gd32f4xx.h"
#endif
#ifdef __cplusplus
extern "C" {
#endif
extern nx_native_can_t nx_gd_can_model;
extern nx_native_can_t nx_gd_can1_model;
bool nx_gd_can_test_irq_busy(IRQn_Type vector);
void nx_gd_can_test_irq_clear(IRQn_Type vector);
void nx_gd_can_test_reset(void);
void nx_gd_can_test_write(uintptr_t base, unsigned offset, uint32_t value);
#ifdef __cplusplus
}
#endif
#undef NX_CAN_WRITE
#define NX_CAN_WRITE(base, offset, value)                                      \
    nx_gd_can_test_write((base), (offset), (value))
#define NX_GD_CAN_BASE           ((uintptr_t)&nx_gd_can_model.hardware)
#define NX_GD_CAN1_BASE          ((uintptr_t)&nx_gd_can1_model.hardware)
#define NX_GD_CAN_IRQ_BUSY(irq)  nx_gd_can_test_irq_busy(irq)
#define NX_GD_CAN_IRQ_CLEAR(irq) nx_gd_can_test_irq_clear(irq)
#define NX_GD_CAN_IRQ_GROUP()    3U
#define NX_GD_CAN_RESET_POLL()   nx_gd_can_test_reset()
#endif /* NX_GD32_CAN_TEST_MODEL_H */
