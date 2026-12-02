/**
 * \file            model.h
 * \brief           Cortex interrupt and write-one-to-clear EXTI boundaries
 * \author          Nexus Team
 */
#ifndef NX_GD32_EXTI_MODEL_H
#define NX_GD32_EXTI_MODEL_H
#include "system_model.h"
#ifdef __cplusplus
extern "C" {
#endif
void nx_gd32_model_exti_ack(uint32_t bits);
#ifdef __cplusplus
}
#endif
#define NX_GD32_EXTI_ACK(bits) nx_gd32_model_exti_ack(bits)
#endif
