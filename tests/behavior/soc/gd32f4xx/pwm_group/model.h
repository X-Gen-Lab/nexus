/**
 * \file model.h
 * \brief Controlled shadow updates, rc_w0 break, and Cortex interrupt model.
 * \author Nexus Team
 */
#ifndef NX_GD_GROUP_MODEL_H
#define NX_GD_GROUP_MODEL_H
#include "system_model.h"
#ifdef __cplusplus
extern "C" {
#endif
void nx_gd_group_model_write(volatile uint32_t* reg, uint32_t value);
void nx_gd_group_model_ack(uint32_t flags);
#ifdef __cplusplus
}
#endif
#define NX_GD_PAIR_ACK(flags) nx_gd_group_model_ack(flags)
#define NX_GD_GROUP_WRITE(reg, value)                                          \
    nx_gd_group_model_write(&(reg), (uint32_t)(value))
#endif
