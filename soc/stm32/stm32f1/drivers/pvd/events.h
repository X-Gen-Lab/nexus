/**
 * \file            events.h
 * \brief           Private PVD comparator and exclusive EXTI16 owner.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_PVD_EVENTS_H
#define NEXUS_STM32F1_PVD_EVENTS_H
#include "drivers/exti/ring.h"
#include "drivers/pvd/instance.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    nx_exti_event_t* storage;
    size_t capacity;
    nx_exti_edge_t edge;
    uint8_t threshold_code;
    uint8_t priority;
} nx_stm32f1_pvd_events_config_t;

typedef struct {
    const nx_stm32f1_pvd_events_config_t* config;
    nx_stm32f1_exti_ring_t ring;
    nx_stm32f1_pvd_t comparator;
    uint8_t saved_priority;
    bool source_owned;
    bool live;
} nx_stm32f1_pvd_events_t;

nx_result_t
nx_stm32f1_pvd_events_admit(const nx_stm32f1_pvd_events_t* state,
                            const nx_stm32f1_pvd_events_config_t* config);
nx_result_t
nx_stm32f1_pvd_events_prepare(nx_stm32f1_pvd_events_t* state,
                              const nx_stm32f1_pvd_events_config_t* config);
nx_result_t nx_stm32f1_pvd_events_close(nx_stm32f1_pvd_events_t* state);
void nx_stm32f1_pvd_events_irq(nx_stm32f1_pvd_events_t* state);
extern const nx_exti_ops_t nx_stm32f1_pvd_events_ops;
#ifdef __cplusplus
}
#endif
#endif
