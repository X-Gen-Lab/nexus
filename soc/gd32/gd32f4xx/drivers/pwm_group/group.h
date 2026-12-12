/**
 * \file group.h
 * \brief Statically selected three-phase TIMER0 output group.
 * \author Nexus Team
 */
#ifndef NX_GD32_PWM_GROUP_H
#define NX_GD32_PWM_GROUP_H
#include "drivers/advanced_pwm/advanced_pwm.h"
#include "nexus/io/pwm_group.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_gd_pair_t pair;
    uint32_t compare[3];
    bool staged, quarantined;
} nx_gd_group_t;
nx_result_t nx_gd_group_prepare(nx_gd_group_t* group,
                                const nx_gd_pair_config_t* config);
nx_result_t nx_gd_group_close(nx_gd_group_t* group);
void nx_gd_group_irq(nx_gd_group_t* group);
bool nx_gd_group_core_ready(nx_gd_pair_t* state);
bool nx_gd_group_core_fault(nx_gd_pair_t* state);
void nx_gd_group_core_isolate(nx_gd_pair_t* state);
extern const nx_pwm_group_ops_t nx_gd_group_ops;
#ifdef __cplusplus
}
#endif
#endif
