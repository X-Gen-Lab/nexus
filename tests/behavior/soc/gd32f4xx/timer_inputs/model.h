/**
 * \file model.h
 * \brief Timer rc_w0 status, software update and destructive CCR input reads.
 * \author Nexus Team
 */
#ifndef NX_GD_TIMER_INPUT_MODEL_H
#define NX_GD_TIMER_INPUT_MODEL_H
#include "system_model.h"
#ifdef __cplusplus
extern "C" {
#endif
void nx_gd_capture_model_write(volatile uint32_t* reg, uint32_t value);
uint32_t nx_gd_capture_model_read(volatile uint32_t* reg);
#ifdef __cplusplus
}
#endif
#define NX_TIMER_WRITE(reg, value)                                             \
    nx_gd_capture_model_write(&(reg), (uint32_t)(value))
#define NX_TIMER_READ(reg) nx_gd_capture_model_read(&(reg))
#endif
