/**
 * \file model.h
 * \brief Host NVIC bank and write-one events for I2S1
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_AUDIO_MODEL_H
#define NX_GD403_AUDIO_MODEL_H
#include "gd32f403.h"
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t audio_irq_enabled[80], audio_irq_pending[80],
    audio_irq_active[80], audio_irq_priority[80];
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
#define NVIC_GetEnableIRQ(i)    audio_irq_enabled[(i)]
#define NVIC_GetPendingIRQ(i)   audio_irq_pending[(i)]
#define NVIC_GetActive(i)       audio_irq_active[(i)]
#define NVIC_GetPriority(i)     audio_irq_priority[(i)]
#define NVIC_SetPriority(i, v)  (audio_irq_priority[(i)] = (v))
#define NVIC_EnableIRQ(i)       (audio_irq_enabled[(i)] = 1U)
#define NVIC_DisableIRQ(i)      (audio_irq_enabled[(i)] = 0U)
#define NVIC_ClearPendingIRQ(i) (audio_irq_pending[(i)] = 0U)
#endif
