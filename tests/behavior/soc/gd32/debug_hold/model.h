/**
 * \file            model.h
 * \brief           External debug control registers and rejected writes
 * \author          Nexus Team
 */
#ifndef NX_GD32_HALT_MODEL_H
#define NX_GD32_HALT_MODEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t gd_hold_value, gd_hold_reject, gd_hold_writes, gd_hold_irq;
void gd_hold_write(uint32_t value);
#ifdef __cplusplus
}
#endif
#if defined(GD32F403)
#include "gd32f403_dbg.h"
#undef DBG_CTL0
#define DBG_CTL0          gd_hold_value
#define NX_MODEL_TIMEBASE DBG_CTL0_TIMER1_HOLD
#define NX_MODEL_OTHER    DBG_CTL0_FWDGT_HOLD
#else
#include "gd32f4xx_dbg.h"
#undef DBG_CTL1
#define DBG_CTL1          gd_hold_value
#define NX_MODEL_TIMEBASE DBG_CTL1_TIMER1_HOLD
#define NX_MODEL_OTHER    DBG_CTL1_FWDGT_HOLD
#define NX_MODEL_RTC      DBG_CTL1_RTC_HOLD
#endif
#define NX_GD_HOLD_WRITE(value) gd_hold_write(value)
#endif
