/**
 * \file            model.h
 * \brief           EXMC registers and the two TLI interrupt vectors
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD470_SDRAM_MODEL_H
#define NX_GD470_SDRAM_MODEL_H
#include "../exmc/model.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t enabled, pending, active, priority;
} nx_test_tli_vector_t;
extern nx_test_tli_vector_t nx_test_tli_vectors[2];
#ifdef __cplusplus
}
#endif
#define NX_TLI_VECTOR(v) nx_test_tli_vectors[(v)-TLI_IRQn]
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_ClearPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#define NVIC_EnableIRQ(v)       (NX_TLI_VECTOR(v).enabled = 1U)
#define NVIC_DisableIRQ(v)      (NX_TLI_VECTOR(v).enabled = 0U)
#define NVIC_GetEnableIRQ(v)    (NX_TLI_VECTOR(v).enabled)
#define NVIC_GetPendingIRQ(v)   (NX_TLI_VECTOR(v).pending)
#define NVIC_ClearPendingIRQ(v) (NX_TLI_VECTOR(v).pending = 0U)
#define NVIC_GetActive(v)       (NX_TLI_VECTOR(v).active)
#define NVIC_GetPriority(v)     (NX_TLI_VECTOR(v).priority)
#define NVIC_SetPriority(v, p)  (NX_TLI_VECTOR(v).priority = (p))
#endif
