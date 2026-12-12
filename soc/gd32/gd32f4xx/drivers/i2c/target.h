/**
 * \file            target.h
 * \brief           Private GD32F470 I2C0 finite target owner
 * \author          Nexus Team
 */
#ifndef NX_GD32_I2C_TARGET_H
#define NX_GD32_I2C_TARGET_H

#include "master.h"
#include "nexus/io/i2c_target.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    nx_gd32_i2c_t bus;
    nx_i2c_target_request_t* active;
    uint64_t generation;
    nx_result_t terminal;
    uint32_t faults;
    uint16_t count;
    uint8_t address;
    uint8_t event_priority;
    uint8_t error_priority;
    bool matched;
    bool closing;
    bool vectors_owned;
} nx_gd32_i2c_target_t;

extern const nx_i2c_target_ops_t nx_gd32_i2c_target_ops;

/** \brief Validate static target inputs and cold I2C0/IRQ ownership. */
nx_result_t nx_gd32_i2c_target_admit(nx_gd32_i2c_target_t* state, uint32_t pclk,
                                     uint32_t rate, uint32_t address);
/** \brief Capture the passive pad/clock receipt, with ACK still withdrawn. */
nx_result_t nx_gd32_i2c_target_prepare(nx_gd32_i2c_target_t* state,
                                       uint32_t pclk, uint32_t rate,
                                       uint32_t address);
/** \brief Stop delivery and restore only pads, vectors and gate owned here. */
nx_result_t nx_gd32_i2c_target_close(nx_gd32_i2c_target_t* state);
/** \brief Advance at most one bounded I2C0 wire event before Thread settlement.
 */
void nx_gd32_i2c_target_irq(nx_gd32_i2c_target_t* state);

#ifdef __cplusplus
}
#endif
#endif
