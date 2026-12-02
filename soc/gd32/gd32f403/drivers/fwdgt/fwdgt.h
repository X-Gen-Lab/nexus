/**
 * \file            fwdgt.h
 * \brief           Private F403 independent watchdog owner
 * \author          Nexus Team
 */
#ifndef NX_GD403_FWDGT_H
#define NX_GD403_FWDGT_H
#include "nexus/core/time.h"
#include "nexus/io/watchdog.h"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_time_us_t guard_from;
    uint16_t reload;
    uint8_t prescaler;
    uint8_t effects;
} nx_gd403_fwdgt_t;

nx_result_t nx_gd403_fwdgt_prepare(nx_gd403_fwdgt_t* owner);
nx_result_t nx_gd403_fwdgt_close(nx_gd403_fwdgt_t* owner);
extern const nx_watchdog_ops_t nx_gd403_fwdgt_ops;
#ifdef __cplusplus
}
#endif
#endif
