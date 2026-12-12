/**
 * \file            system_model.h
 * \brief           External Cortex interrupt boundaries for GD32 System tests
 * \author          Nexus Team
 */
#ifndef NX_GD32_SYSTEM_MODEL_H
#define NX_GD32_SYSTEM_MODEL_H
#include "gd32f4xx.h"
#if defined(NX_GD32_SHARED_SYSCFG) && NX_GD32_SHARED_SYSCFG
/* Move only the EXMC register page out of the host ASan shadow gap.
 * The external memory bank keeps its hardware address. */
#include "gd32f4xx_exmc.h"
#undef EXMC
#define EXMC UINT32_C(0x65000000)
#endif
#ifdef __cplusplus
extern "C" {
#endif
uint32_t nx_gd32_system_irq_enabled(IRQn_Type irq);
uint32_t nx_gd32_system_irq_pending(IRQn_Type irq);
uint32_t nx_gd32_system_irq_active(IRQn_Type irq);
uint32_t nx_gd32_system_irq_get_priority(IRQn_Type irq);
void nx_gd32_system_irq_priority(IRQn_Type irq, uint32_t value);
void nx_gd32_system_irq_enable(IRQn_Type irq);
void nx_gd32_system_irq_disable(IRQn_Type irq);
void nx_gd32_system_irq_clear(IRQn_Type irq);
#ifdef __cplusplus
}
#endif
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_ClearPendingIRQ
#define NVIC_GetEnableIRQ(irq)       nx_gd32_system_irq_enabled(irq)
#define NVIC_GetPendingIRQ(irq)      nx_gd32_system_irq_pending(irq)
#define NVIC_GetActive(irq)          nx_gd32_system_irq_active(irq)
#define NVIC_GetPriority(irq)        nx_gd32_system_irq_get_priority(irq)
#define NVIC_SetPriority(irq, value) nx_gd32_system_irq_priority(irq, value)
#define NVIC_EnableIRQ(irq)          nx_gd32_system_irq_enable(irq)
#define NVIC_DisableIRQ(irq)         nx_gd32_system_irq_disable(irq)
#define NVIC_ClearPendingIRQ(irq)    nx_gd32_system_irq_clear(irq)
#endif /* NX_GD32_SYSTEM_MODEL_H */
