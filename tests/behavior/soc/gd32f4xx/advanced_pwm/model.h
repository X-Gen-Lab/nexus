/**
 * \file model.h
 * \brief TIMER rc_w0 register model and Cortex interrupt boundaries.
 * \author Nexus Team
 */
#ifndef NX_GD_PAIR_MODEL_H
#define NX_GD_PAIR_MODEL_H
#include "system_model.h"
#ifdef __cplusplus
extern "C" {
#endif
void nx_gd_pair_model_ack(uint32_t flags);
#ifdef __cplusplus
}
#endif
#define NX_GD_PAIR_ACK(flags) nx_gd_pair_model_ack(flags)
#endif
