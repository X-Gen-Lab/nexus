/** \file nvic_model.h
 * \brief Model write-one NVIC disable semantics for native Cortex registers
 * \author Nexus Team
 */
#ifndef NX_GD32_WINDOW_NVIC_MODEL_H
#define NX_GD32_WINDOW_NVIC_MODEL_H
#include "compiler.h"
#if defined(GD32F470)
#include "gd32f4xx.h"
#else
#include "gd32f403.h"
#endif
#undef NVIC_DisableIRQ
static inline void nx_wwdgt_model_disable(IRQn_Type irq) {
    uint32_t index = (uint32_t)irq / 32U;
    uint32_t bit = 1U << ((uint32_t)irq % 32U);
    NVIC->ICER[index] = bit;
    NVIC->ISER[index] &= ~bit;
}
#define NVIC_DisableIRQ(irq) nx_wwdgt_model_disable(irq)
#endif
