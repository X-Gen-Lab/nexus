/**
 * \file timer_input.h
 * \brief Cold GPIO AF, APB and interrupt receipts for GD32 timer inputs.
 * \author Nexus Team
 */
#ifndef NX_GD_TIMER_INPUT_H
#define NX_GD_TIMER_INPUT_H
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
typedef struct {
    uint32_t registers, gpio, bank_bit, pins, mode_mask, af_mask, af_value,
        apb_bit;
    rcu_periph_enum gate;
    rcu_periph_reset_enum reset;
    IRQn_Type irq;
} nx_gd_timer_input_hw_t;
typedef struct {
    const nx_gd_timer_input_hw_t* hw;
    uint32_t mode, pull, af;
    uint8_t previous_priority;
    bool gated, owned, pads, vector, resetting;
} nx_gd_timer_input_lease_t;
bool nx_gd_timer_input_task(void);
bool nx_gd_timer_input_live(const nx_gd_timer_input_hw_t* hw);
bool nx_gd_timer_input_pads_live(const nx_gd_timer_input_hw_t* hw);
bool nx_gd_timer_input_quiet(IRQn_Type irq);
nx_result_t nx_gd_timer_input_acquire(nx_gd_timer_input_lease_t* p,
                                      const nx_gd_timer_input_hw_t* hw);
nx_result_t nx_gd_timer_input_vector(nx_gd_timer_input_lease_t* p,
                                     uint8_t priority);
nx_result_t nx_gd_timer_input_unvector(nx_gd_timer_input_lease_t* p);
nx_result_t nx_gd_timer_input_release(nx_gd_timer_input_lease_t* p);
#endif
