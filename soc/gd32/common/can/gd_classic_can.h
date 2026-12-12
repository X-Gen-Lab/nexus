/**
 * \file            gd_classic_can.h
 * \brief           GD32 classic CAN silent-loopback assembly
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_CAN_H
#define NX_GD32_CAN_H
#include "can_controller.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint8_t gate;
    uint8_t programmed;
} nx_gd_can_lease_t;
typedef struct {
    nx_can_filter_domain_t* domain;
    nx_gd_can_lease_t* lease;
    nx_can_event_t* events;
    size_t capacity;
    nx_can_timing_t timing;
    nx_irq_policy_t irq_policy;
    uint32_t drain_timeout_us;
    uint32_t poll_limit;
    uint8_t index;
    uint8_t priority;
    bool fifo_order;
} nx_gd_can_config_t;
nx_result_t nx_gd_can_prepare(nx_can_controller_t* port,
                              const nx_gd_can_config_t* config);
nx_result_t nx_gd_can_close(nx_can_controller_t* port,
                            nx_gd_can_lease_t* lease);
#ifdef __cplusplus
}
#endif
#endif /* NX_GD32_CAN_H */
